/* cd_music.c - see cd_music.h.
 *
 * After the drivers of Rusty (sound.c, cd.c), Z-Fighter (pcfx_cdda.c) and FE_game (pfx_bgm.c). Command formats: NEC's SCSI
 * command manual (DOCUMENTATION, SCSICMD: AUDIO TRACK SEARCH D8, PLAY D9, STILL DA, SET STOP-TIME DB, READ SUBCODE-Q DD, READ TOC DE).
 *
 * Each rule below was a bug on a console; an emulator forgives most of them:
 *   1. D8 has PLAY = 0. It answers when the head has ARRIVED (seconds on a burned disc). Only then is D9 sent.
 *   2. Nothing is asked and nothing else is sent while the head is on its way.
 *   3. A refused D9 is sent again by itself. A new D8 would begin the seek again, and the next D9 would be refused too.
 *   4. Positions are M:S:F in BCD out of the disc's TOC; track numbers (BCD) are only the way without a TOC.
 *   5. Nothing waits for the drive: a command's bytes go over in steps, its answer comes a piece at a time, and each pump goes as far as the
 *      drive is ready. The drive takes some 80 display lines from the selection to the first byte, 13 ms while it plays.
 *      eris_scsi_command / eris_scsi_status wait for it.
 *   6. Interrupts are off for one KING register pair at a time, never for a wait.
 *   7. A command given up on must leave the bus free, or every later one fails, data reads as well.
 */
#include <pcfx/types.h>
#include <pcfx/v810.h>
#include <pcfx/sound.h>
#include <eris/cd.h>
#include "cd_music.h"

/* times in fields */
#define QUIET         8         /* from the end of a data read to the D8 */
#define SPACING       8         /* between two tries of a D9, and before a DD */
#define D9_TRIES     16         /* refusals of a D9 before the D8 counts as lost */
#define STARTS        4         /* failed starts before the drive gets a rest */
#define REST        600
#define SEEK_LIMIT 1200         /* D8, D9: a burned disc's seek took 399 */
#define QUICK_LIMIT 180         /* commands without a seek */
#define ASK_EVERY   600         /* a DD costs a console up to a field: ask rarely */
#define ASK_END     150         /* and not near the end of a track played once: the drive may hang on the question */
#define READY_LIMIT 600         /* after a reset, until the drive has the disc again */
#define MAX_RESETS    4         /* in a row: a drive that no reset brings back is left alone */

volatile struct cd_music_debug g_cd_music;

/* ------------------------------------------------------------------ the bus */
#define SEL        0x02         /* port 0x602, the bus lines: reading it needs no KING register select */
#define REQ        0x20
#define BSY        0x40
#define PHASE      0x1C         /* MSG, C/D, I/O; they mean something only while REQ is up */
#define DATA_IN    0x04
#define COMMAND    0x08
#define STATUS     0x0C
#define MESSAGE_IN 0x1C
#define SPINS      0x20000u
#define SHORT      48               /* looks at the bus for what comes at once, between two bytes */
#define HAND_FIELDS  30             /* a drive that does not take a command in that time will not */
#define HAND_STALLS  8
#define NO_ANSWER  0xFF

static unsigned bus(void)
{
    unsigned v;
    __asm__ volatile ("in.h 0x602[r0], %0" : "=r"(v) : : "memory");
    return v & 0xFF;
}

/* One KING register. Select and data belong together: an interrupt between them that touches KING would send the data elsewhere.
 * It leaves KRAM's data port (0x0E) selected: a KRAM stream that goes on must not write to a SCSI register (bit 7 of one resets the drive). */
static __attribute__((noinline)) void kreg(unsigned reg, unsigned value)
{
    const int psw = irq_disable();
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.h %1, 0x604[r0]\n\tout.h %2, 0x600[r0]"
                      : : "r"(reg), "r"(value), "r"(0x0E) : "memory");
    irq_restore(psw);
}

static int bus_wait(unsigned mask, unsigned want)
{
    u32 n;
    for (n = SPINS; n; n--)
        if ((bus() & mask) == want) return 1;
    return 0;
}

static void lines_off(void) { kreg(1, 0); kreg(3, 0); }

/* One byte from the drive: 1 = here it is, 0 = it offers another phase, -1 = nothing. */
static int byte_in(unsigned phase, u8 *byte)
{
    unsigned lines, data;
    u32 n = SPINS;
    int psw, ok;

    for (;;) {
        lines = bus();
        if (!(lines & BSY)) return -1;
        if (lines & REQ) break;
        if (!--n) return -1;
    }
    if ((lines & PHASE) != phase) return 0;
    psw = irq_disable();
    __asm__ volatile ("out.h %1, 0x600[r0]\n\tout.h %2, 0x604[r0]\n\t"      /* register 3 mirrors the phase */
                      "out.h r0, 0x600[r0]\n\tin.h 0x604[r0], %0\n\t"
                      "out.h %3, 0x600[r0]\n\tout.h %4, 0x604[r0]\n\t"      /* ACK */
                      "out.h %5, 0x600[r0]"
                      : "=&r"(data) : "r"(3), "r"((lines >> 2) & 7u), "r"(1), "r"(0x10), "r"(0x0E) : "memory");
    irq_restore(psw);
    ok = bus_wait(REQ, 0);
    kreg(1, 0);
    *byte = (u8)data;
    return ok ? 1 : -1;
}

/* ------------------------------------------------------------- one command */
enum { HAND_FREE, HAND_SELECT, HAND_BYTES };
static struct {
    u8 want, loop, paused, volume;  /* what the game asked for; want 0 = nothing */
    u8 state;                       /* the drive, on the way to `want` */
    u8 halt;                        /* it still plays what nobody wants: a DA is owed */
    u8 reading;                     /* between before_read and after_read */
    u8 quiet;                       /* a read is over: the next pump starts QUIET */
    u8 wake, stop_time;             /* owed after a reset: TEST UNIT READY until good, then SET STOP-TIME */
    u8 op, busy, stale;             /* the command in flight; what it was for is over */
    u8 loops;                       /* the drive repeats the track by itself (mode 4) */
    u8 d9_tries, bad, fails, checked;
    int applied;                    /* the level in KING's ports, -1 = not known */
    u32 now, sent, next, asked;     /* next: no command before this field */
    u32 from, t0;                   /* the track was `from` sectors in at field t0 */
    u32 since;                      /* when the drive was first asked whether it is ready */
    u8 data[10];
    u32 got;
    u8 cdb[10], hand, at, stalls;   /* the command on its way to the drive */
    u8 stuck;                       /* bus resets with no good answer since */
} m;

static int before(u32 field) { return (s32)(m.now - field) < 0; }

/* Selects the drive and gives it the command's bytes, as far as it goes without waiting: the drive takes some 80 display lines from the selection to
 * the first byte (up to 13 ms while it plays), and a game has no time for that in a frame. A handshake stands still as long as one likes, so the next
 * call goes on where this one stopped. 1 = the drive has the command, 0 = not yet, -1 = it does not take it. */
static int soon(unsigned mask, unsigned want)       /* what comes at once, between two bytes */
{
    int n;
    for (n = SHORT; n; n--)
        if ((bus() & mask) == want) return 1;
    return 0;
}
static int hand_on(void)
{
    const int length = m.cdb[0] < 0x20 ? 6 : 10;
    volatile int settle;

    if (m.hand == HAND_FREE) {
        if (!soon(BSY | SEL, 0)) goto wait;         /* never into the end of the last command */
        kreg(3, 0);
        kreg(0, 0x84);                              /* our id and the drive's */
        kreg(1, 1);
        for (settle = 0; settle < 8; settle++) { }
        kreg(1, 5);                                 /* SEL */
        m.hand = HAND_SELECT;
    }
    if (m.hand == HAND_SELECT) {
        if (!soon(BSY, BSY)) goto wait;
        kreg(1, 0);
        m.hand = HAND_BYTES;
    }
    for (; m.at < length; m.at++) {
        if (!soon(REQ, REQ)) goto wait;
        if ((bus() & PHASE) != COMMAND) goto refused;
        if (!m.at) kreg(3, 2);
        kreg(0, m.cdb[m.at]);                       /* the byte, then ACK */
        kreg(1, 1);
        kreg(1, 0x11);
        if (!bus_wait(REQ, 0)) goto refused;
        kreg(1, 1);
    }
    lines_off();
    return 1;
wait:                                               /* (both: a program that did not pump for a while has not used up the drive's time) */
    if (m.now - m.sent <= HAND_FIELDS || ++m.stalls < HAND_STALLS) return 0;
refused:
    lines_off();
    return -1;
}

/* Leaves the bus free. A drive that holds on to it after that lets go only on a reset. */
static void let_go(void)
{
    u8 b;
    int n;
    for (n = 0; n < 256 && (bus() & BSY); n++) {
        const unsigned phase = bus() & PHASE;
        if ((phase != DATA_IN && phase != STATUS && phase != MESSAGE_IN) || byte_in(phase, &b) < 0) break;
    }
    lines_off();
    if ((bus() & BSY) && m.stuck < MAX_RESETS) {
        eris_cd_reset();
        m.stuck++;
        g_cd_music.resets++;
        m.wake = m.stop_time = 1;                   /* a reset undoes SET STOP-TIME */
    }
}

static int send(const u8 *cdb)
{
    int i, r;
    m.op = cdb[0]; m.stale = 0; m.got = 0; m.sent = m.now;
    for (i = 0; i < 10; i++) m.cdb[i] = cdb[i];
    m.hand = HAND_FREE; m.at = m.stalls = 0;
    r = hand_on();
    m.busy = (u8)(r > 0 ? 1 : r ? 0 : 2);
    if (!m.busy) let_go();
    return m.busy;
}

/* The status of the command in flight (0 = good), -1 = no answer yet, NO_ANSWER = given up. */
static int poll(void)
{
    unsigned lines;
    int st = -1;
    u8 b, msg;

    if (m.busy == 2) {                              /* still on its way to the drive */
        const int r = hand_on();
        if (!r) return -1;
        if (r > 0) { m.busy = 1; return -1; }
        st = NO_ANSWER;
    } else {
        lines = bus();
        if (!(lines & BSY)) st = NO_ANSWER;
        else if (lines & REQ) {
            /* what it has now: behind the last byte the status is 150 display lines away */
            while ((lines & (REQ | PHASE)) == (REQ | DATA_IN)) {
                if (byte_in(DATA_IN, &b) != 1) { st = NO_ANSWER; break; }
                if (m.got < sizeof m.data) m.data[m.got++] = b;
                (void)soon(REQ, REQ);
                lines = bus();
            }
            if (st < 0 && (lines & REQ) && (lines & PHASE) != DATA_IN) {
                st = NO_ANSWER;
                if (byte_in(STATUS, &b) == 1 && byte_in(MESSAGE_IN, &msg) == 1 && bus_wait(BSY | SEL, 0)) st = b;
                kreg(3, 0);
            }
        }
        if (st < 0 && m.now - m.sent > (m.op == 0xD8 || m.op == 0xD9 ? SEEK_LIMIT : QUICK_LIMIT)) st = NO_ANSWER;
    }
    if (st >= 0) {
        m.busy = 0;
        if (!st) m.stuck = 0;
        if (st == NO_ANSWER) let_go();
    }
    return st;
}

/* For the few places that do wait: counts fields by the raster counter (port 0x300, read until two reads agree). */
static unsigned raster(void)
{
    unsigned a, b;
    do {
        __asm__ volatile ("in.h 0x300[r0], %0\n\tin.h 0x300[r0], %1" : "=&r"(a), "=&r"(b));
    } while ((a ^ b) & 0x3FE0);
    return (a >> 5) & 0x1FF;
}
static void count_fields(void)
{
    static unsigned last;
    const unsigned line = raster();
    if (line < last) m.now++;
    last = line;
}
static int finish(void)
{
    int st;
    while ((st = poll()) < 0) count_fields();
    return st;
}
static void rest(u32 fields) { const u32 t = m.now; while (m.now - t < fields) count_fields(); }

/* ----------------------------------------------------------------- the TOC */
static u32 g_lba[101];                              /* [t] of track t, [last + 1] of the lead-out; 0 = not known */
static int g_last, g_data, g_music, g_music_last;

static u8 bcd(u32 v) { return (u8)(v / 10u << 4 | v % 10u); }
static u32 unbcd(u8 v) { return (u32)(v >> 4) * 10u + (v & 15u); }
static int is_bcd(u8 v) { return v < 0xA0 && (v & 15) < 10; }

static int quick(u8 op, u8 a, u8 b)
{
    const u8 cdb[10] = { op, a, b };
    return send(cdb) ? finish() : NO_ANSWER;
}
static int toc_lba(u32 *lba)                        /* M:S:F out of the answer */
{
    const u8 *d = m.data;
    u32 a;
    if (m.got < 3 || !is_bcd(d[0]) || !is_bcd(d[1]) || !is_bcd(d[2])) return 0;
    a = (unbcd(d[0]) * 60u + unbcd(d[1])) * 75u + unbcd(d[2]);
    if (a < 150u) return 0;
    *lba = a - 150u;
    return 1;
}
static int read_toc(void)
{
    int t, last;

    g_data = g_music = g_music_last = 0;
    if (quick(0xDE, 0, 0) || m.got < 2 || !is_bcd(m.data[1])) return 0;
    last = (int)unbcd(m.data[1]);
    if (last < 1) return 0;
    if (quick(0xDE, 1, 0) || !toc_lba(&g_lba[last + 1])) return 0;
    for (t = 1; t <= last; t++) {
        if (quick(0xDE, 2, bcd((u32)t)) || m.got < 4 || !toc_lba(&g_lba[t])) return 0;
        if (m.data[3] & 4) { if (!g_data) g_data = t; }
        else if (g_data && !g_music) g_music = g_music_last = t;
        else if (g_music && g_music_last == t - 1) g_music_last = t;
    }
    g_last = last;
    return 1;
}

int cd_music_init(void)
{
    int tries;

    m.volume = 63; m.applied = -1;
    m.now = 0;
    cdda_set_volume(0, 0); m.applied = 0;
    if (bus() & BSY) let_go();                      /* no reset at boot unless the drive holds the bus */
    for (tries = 0; !g_last && tries < 4; tries++) {
        const u32 t = m.now;
        int st;
        while ((st = quick(0x00, 0, 0)) != 0 && m.now - t < READY_LIMIT) rest(SPACING);     /* TEST UNIT READY: the first answers may be refusals */
        if (st) break;
        m.wake = 0;
        m.stop_time = quick(0xDB, 0, 0) != 0;       /* SET STOP-TIME 0: the motor never stops by itself (it is slow for seconds after that) */
        (void)read_toc();
    }
    if (!g_last) { int t; for (t = 0; t < 101; t++) g_lba[t] = 0; g_data = g_music = g_music_last = 0; }
    m.next = m.now;
    m.quiet = 1;
    return g_last != 0;
}

int cd_music_first(void) { return g_music; }
int cd_music_last(void) { return g_music_last; }
int cd_music_data_track(void) { return g_data; }
u32 cd_music_lba(int track) { return track >= 1 && track <= g_last + 1 ? g_lba[track] : 0; }

/* --------------------------------------------------------------- the music */
static u32 length(void)                             /* sectors of the wanted track, 0 = not known */
{
    const u32 a = cd_music_lba(m.want), z = cd_music_lba(m.want + 1);
    return a && z > a ? z - a : 0;
}
static u32 position(void) { return m.from + (m.now - m.t0) * 1251u / 1000u; }      /* 75 sectors a second, 59.94 fields */

static void apply_volume(void)                      /* heard from the D9 on: the head stands at the track, nothing else can sound */
{
    const int v = m.want && !m.paused && !m.reading && (m.state == CD_MUSIC_STARTING || m.state == CD_MUSIC_PLAYING) ? m.volume : 0;
    if (v != m.applied) { cdda_set_volume((u8)v, (u8)v); m.applied = v; }
}

/* The drive is taken off the track; where it was is kept. A command in flight is not cut short: its answer comes, and is ignored. */
static void leave(void)
{
    if (m.state == CD_MUSIC_PLAYING) {
        const u32 n = length();
        m.from = n ? position() % n : 0;
    }
    if (m.state == CD_MUSIC_STARTING || m.state == CD_MUSIC_PLAYING) m.halt = 1;
    if (m.state != CD_MUSIC_OVER) m.state = CD_MUSIC_IDLE;
    m.stale = 1;
}

static void audio(u8 op, u8 mode, int track, s32 offset)       /* D8 or D9 */
{
    const u32 lba = cd_music_lba(track);
    u8 cdb[10] = { op, mode };
    if (lba) {
        const u32 a = lba + 150u + (u32)offset;
        cdb[2] = bcd(a / 4500u); cdb[3] = bcd(a / 75u % 60u); cdb[4] = bcd(a % 75u);
        cdb[9] = 0x40;                              /* M:S:F */
    } else {
        cdb[2] = bcd((u32)track);
        cdb[9] = 0x80;                              /* a track number */
    }
    send(cdb);
}

static void again(void)                             /* this start has failed: from the D8, never silent for good */
{
    leave();
    m.next = m.now + SPACING;
    if (++m.fails >= STARTS) { m.fails = 0; m.next = m.now + REST; }
    g_cd_music.restarts++;
}

static void answered(int st)
{
    if (st) g_cd_music.refused++;
    if (m.op == 0x00) {                             /* after a reset: until the drive has the disc */
        m.wake = st && m.now - m.since < READY_LIMIT ? 2 : 0;
        m.next = m.now + SPACING;
    } else if (m.op == 0xDB) m.stop_time = 0;
    if (m.stale) return;

    if (m.op == 0xD8) {
        if (st) { again(); return; }
        m.state = CD_MUSIC_ARMED;
        m.d9_tries = 0;
    } else if (m.op == 0xD9) {
        if (!st) {
            m.state = CD_MUSIC_PLAYING;
            m.t0 = m.now; m.asked = m.now + SPACING; m.bad = m.checked = 0;
        } else if (st != NO_ANSWER && ++m.d9_tries < D9_TRIES) {
            m.state = CD_MUSIC_ARMED;               /* the same D9 again: no new seek */
            m.next = m.now + SPACING;
        } else again();
    } else if (m.op == 0xDD && m.state == CD_MUSIC_PLAYING) {
        /* 0: 0 = plays, 1 still, 2 paused, 3 stopped; 2: track; 4..6: M:S:F into the track */
        const u8 *q = m.data;
        m.checked = 1;
        if (st || m.got < 7) return;                /* no answer proves nothing: it is heard anyway */
        if (q[0] == 0 && q[2] == bcd(m.want)) {
            m.from = (unbcd(q[4]) * 60u + unbcd(q[5])) * 75u + unbcd(q[6]);
            m.t0 = m.now;
            m.bad = m.fails = 0;
            g_cd_music.confirmed++;
        } else if (++m.bad >= 3) again();           /* once or twice: not off yet, or going back to its beginning */
        else m.asked = m.now + SPACING;
    }
}

static void step(void)                              /* takes an answer, or sends one command */
{
    static const u8 READY[10] = { 0x00 }, STOP_TIME[10] = { 0xDB }, STILL[10] = { 0xDA }, SUBQ[10] = { 0xDD, 10 };
    const u32 n = length();

    if (m.busy) {
        const int st = poll();
        if (st >= 0) answered(st);
        return;
    }
    if (before(m.next)) return;
    if (m.wake) {
        if (m.wake == 1) { m.wake = 2; leave(); m.halt = 0; m.since = m.now; }
        send(READY);
        return;
    }
    if (m.stop_time) { send(STOP_TIME); return; }
    if (!m.want || m.paused) {
        if (m.halt) { m.halt = 0; send(STILL); }
        return;
    }
    switch (m.state) {
    case CD_MUSIC_IDLE:
        if (m.from + 75u >= n) m.from = 0;          /* (also without a TOC) */
        m.halt = 0;                                 /* the seek stops what plays */
        m.state = CD_MUSIC_SEEKING;
        g_cd_music.seeks++;
        audio(0xD8, 0, m.want, (s32)m.from);
        if (!m.busy) again();
        break;
    case CD_MUSIC_ARMED:
        /* Mode 4: the drive repeats from the place of the D8, for ever, without us. From further in: once to the end (3), then from the top.
         * The end is 2 sectors before the next track: a drive that stops late does not play its first note. */
        m.state = CD_MUSIC_STARTING;
        m.loops = m.loop && !m.from;
        g_cd_music.plays++;
        audio(0xD9, m.loops ? 4 : 3, m.want + 1, -2);
        if (!m.busy) again();
        break;
    case CD_MUSIC_PLAYING: {
        const u32 at = position();
        if (!m.loops && n && at + 2u >= n) {        /* played to its end */
            m.from = 0;
            m.state = m.loop ? CD_MUSIC_IDLE : CD_MUSIC_OVER;
        } else if (!before(m.asked) && (m.loops || (n ? at + ASK_END < n : !m.checked))) {
            m.asked = m.now + ASK_EVERY;
            g_cd_music.checks++;
            send(SUBQ);
        }
        break;
    }
    default: break;
    }
}

void cd_music_pump(u32 fields)
{
    m.now = fields;
    if (m.reading) return;                          /* the bus belongs to the read */
    if (m.quiet) { m.quiet = 0; m.next = m.now + QUIET; }
    step();
    apply_volume();
    g_cd_music.state = m.state;
}

void cd_music_play(int track, int loop)
{
    if (track < 1 || track > 99) { cd_music_stop(); return; }
    loop = loop != 0;
    if (track == m.want && loop == m.loop && m.state != CD_MUSIC_OVER) { m.paused = 0; return; }
    leave();
    m.want = (u8)track; m.loop = (u8)loop; m.paused = 0;
    m.state = CD_MUSIC_IDLE;
    m.from = 0; m.fails = 0;
    if ((s32)(m.next - m.now) > QUIET) m.next = m.now;      /* (not the last track's REST) */
    apply_volume();                                 /* the old track is silent at once */
}

void cd_music_stop(void)
{
    leave();
    m.want = m.paused = 0;
    m.state = CD_MUSIC_IDLE;
    m.from = 0;
    apply_volume();
}

void cd_music_pause(void)
{
    if (!m.want || m.paused) return;
    leave();
    m.paused = 1;
    apply_volume();
}

void cd_music_resume(void) { m.paused = 0; }

void cd_music_volume(int level)
{
    m.volume = (u8)(level < 0 ? 0 : level > 63 ? 63 : level);
    apply_volume();
}

int cd_music_over(void) { return m.want && m.state == CD_MUSIC_OVER; }

void cd_music_before_read(void)
{
    leave();
    m.reading = 1;
    apply_volume();
    if (m.busy) answered(finish());                 /* one command at a time: the read waits for a seek on its way */
    m.halt = 0;                                     /* the read itself stops the music */
}

void cd_music_after_read(void) { m.reading = 0; m.quiet = 1; }
