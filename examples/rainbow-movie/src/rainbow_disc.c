/*
 * rainbow_disc.c - disc access for the RAINBOW movie player (see rainbow_disc.h).
 *
 * Sources: XenoSaga PC-FX port backend/pcfx/src/pfx_cd.c (pfx_cd_to_kram,
 * the movie's chunk reads) and pfx_bgm.c (hand_over / byte_in, the
 * interrupt-friendly SCSI byte routines); FE_game pcfx/src/pfx_cd.c (READ TOC
 * and the TOC-first lookup). Register meanings: vendor/libgamefx scsi.S and
 * eris/scsi.h, DOCUMENTATION C6272 (KING) and the NEC SCSI command set.
 *
 * KING register access is a pair: select (port 0x600), then data (0x604). A
 * pair that an interrupt splits would send the data elsewhere, so every pair
 * here runs with interrupts off; the player's field interrupt also puts the
 * select back before it returns. Waits for the drive poll the SCSI bus lines
 * at port 0x602, which needs no select, with interrupts on.
 */
#include <stdint.h>
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/v810.h>
#include <pcfx/timer.h>
#include <eris/scsi.h>
#include <eris/cd.h>

#include "rainbow_disc.h"
#include "rainbow_player.h"

#define SECTOR_BYTES       2048u
#define SECTOR_WORDS       1024u

#define BUS_REQ            0x20u      /* port 0x602: the drive requests a byte */
#define BUS_BSY            0x40u      /* port 0x602: the bus is busy */
#define BUS_SEL            0x02u

#define SPINS_SHORT        0x40000u
#define SPINS_LONG         0x4000000u /* a seek on a console can take 3 s */

/* How long the drive may work before it counts as wedged. A console's
   drive is much slower than pcfxemu's at its worst: a seek can take 3 s, a
   burned disc's marginal sector 70..156 fields of retries (pcfxemu
   cd-drive-model.md), a sector through the wrong error-correcting window
   ~4.5 s before CHECK CONDITION, and the drive answers again ~2.2 s after a
   bus reset (FE_game PCFX-SCSI-TEST.md A13). The drive finishes every one of
   these by itself; giving up on it sooner turned one retry into a failed
   read, a re-read from the seek and sometimes a bus reset (a picture held
   for seconds, or for good after three of them). So every wait here allows
   15 s, and only a drive that is still busy after that is reset.
   A counted transfer is eight sectors (normally 3-4 fields); one whose
   engine stops taking bytes (REQ up for half a second, which even a KING
   slower than the drive would not leave it) is caught by STUCK_FIELDS. */
#define COMMAND_FIELDS     900u
#define GROUP_FIELDS       900u
/* With the movie track's second copy to go to (Disc_SetPatience), the
   player would rather read that than wait: the drive retries a sector at
   most DRIVE_RETRIES times (vendor MODE SELECT byte 9, 15 by default: the
   70-156 field stalls of a console reading a burned disc), and a group not
   in after `patience` fields is given up, the drive reset at once. */
#define DRIVE_RETRIES      1u
#define DRAIN_FIELDS       300u
#define STUCK_FIELDS       30u

#define SCSI_CMD_READ10        0x28u
#define SCSI_CMD_MODE_SELECT6  0x15u
#define SCSI_CMD_READ_TOC      0x43u
#define SCSI_CMD_REQUEST_SENSE 0x03u
#define SCSI_CMD_MODE_SENSE6   0x1Au

#define SENSE_NOT_READY        2
#define SENSE_MEDIUM_ERROR     3
#define SENSE_ILLEGAL_REQUEST  5
#define SENSE_UNIT_ATTENTION   6

#define MAX_DATA_TRACKS    8

static uint32_t g_linked_track_lba;
static uint32_t g_data_tracks[MAX_DATA_TRACKS];
static int      g_data_track_count;
static int      g_toc_read;              /* 1 once the TOC has been asked for */
static void   (*g_idle)(void);           /* Disc_SetIdle */
static int      g_in_idle;
static uint8_t  g_toc_buffer[4u + 8u * 101u];

/* ------------------------------------------------------------- KING pairs */

static inline void king_write_raw(unsigned reg, unsigned value)
{
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.h %1, 0x604[r0]"
                      : : "r"((uint16_t)reg), "r"((uint16_t)value) : "memory");
}

static inline unsigned king_read_raw(unsigned reg)
{
    unsigned value;

    __asm__ volatile ("out.h %1, 0x600[r0]\n\tin.h 0x604[r0], %0"
                      : "=r"(value) : "r"((uint16_t)reg) : "memory");
    return value & 0xFFFFu;
}

/* One KING register write, interrupts off for its two port accesses only. */
static __attribute__((noinline)) void king_write(unsigned reg, unsigned value)
{
    const int psw = irq_disable();

    king_write_raw(reg, value);
    irq_restore(psw);
}

static unsigned bus_lines(void)
{
    unsigned value;

    __asm__ volatile ("in.h 0x602[r0], %0" : "=r"(value) : : "memory");
    return value;
}

/* The caller's work while the drive is slow (Disc_SetIdle); not nested. */
static void idle(void)
{
    if (g_idle && !g_in_idle)
    {
        g_in_idle = 1;
        g_idle();
        g_in_idle = 0;
    }
}

void Disc_SetIdle(void (*work)(void))
{
    g_idle = work;
}

/* Waits until (bus & mask) == want. 1 = it came, 0 = timed out. */
static int bus_wait(unsigned mask, unsigned want)
{
    uint32_t spins = SPINS_SHORT;

    while ((bus_lines() & mask) != want)
    {
        if (--spins == 0)
        {
            return 0;
        }
    }
    return 1;
}

/* Phase lines are only stable with REQ asserted. In particular a command
   may go directly to CHECK CONDITION without transferring any data. */
static scsi_phase requested_phase(uint32_t spins)
{
    const uint32_t start = Rainbow_FieldCount();
    /* A long wait is a seek or a drive retrying a sector before DATA IN. */
    const int slow = spins >= SPINS_LONG;
    while (spins--)
    {
        unsigned lines = bus_lines();
        if (!(lines & BUS_BSY)) return SCSI_PHASE_BUS_FREE;
        if (lines & BUS_REQ) return eris_scsi_get_phase();
        if (!(spins & 1023u))
        {
            if (Rainbow_FieldCount() - start >= COMMAND_FIELDS) break;
            if (slow) idle();
        }
    }
    return SCSI_PHASE_ILLEGAL;
}

/* ------------------------------------------------------------- SCSI bytes */

/*
 * Select the drive and hand it a command (the steps of eris_scsi_command,
 * without its long interrupts-off stretches). BUS FREE is waited for first: a
 * console's drive lets go of BSY a while after the last command's message
 * byte (libgamefx eris_scsi_command; SCSI test disc B08). 1 = sent.
 */
static int drive_command(const uint8_t *cdb, int length)
{
    volatile int settle;
    int i;

    if (!bus_wait(BUS_BSY | BUS_SEL, 0)) return 0;

    king_write(3, 0);
    king_write(0, 0x84);                 /* our id and the drive's on the bus */
    king_write(1, 1);
    for (settle = 0; settle < 8; settle++)
    {
    }
    king_write(1, 5);                    /* SEL */
    if (!bus_wait(BUS_BSY, BUS_BSY))
    {
        king_write(1, 0);
        return 0;
    }
    king_write(1, 0);

    if (requested_phase(SPINS_SHORT) != SCSI_PHASE_COMMAND) return 0;
    king_write(3, 2);
    for (i = 0; i < length; i++)
    {
        if (!bus_wait(BUS_REQ, BUS_REQ) || eris_scsi_get_phase() != SCSI_PHASE_COMMAND)
        {
            king_write(1, 0);
            king_write(3, 0);
            return 0;
        }
        king_write(0, cdb[i]);           /* the byte, then ACK */
        king_write(1, 1);
        king_write(1, 0x11);
        if (!bus_wait(BUS_REQ, 0))
        {
            king_write(1, 0);
            king_write(3, 0);
            return 0;
        }
        king_write(1, 1);
    }

    king_write(1, 0);
    king_write(3, 0);
    return 1;
}

/*
 * One byte of the drive's answer in `phase`. Its REQ is waited for with
 * interrupts on; only the byte's register sequence runs with them off.
 * Returns 1 with the byte, 0 when the drive offers a byte in another phase
 * (left alone), -1 when it offers none (bus free or timeout).
 */
static int drive_byte_in(int phase, uint8_t *byte)
{
    scsi_phase actual;
    unsigned data;
    int psw;

    actual = requested_phase(SPINS_SHORT);
    if (actual == SCSI_PHASE_BUS_FREE || actual == SCSI_PHASE_ILLEGAL) return -1;
    if ((int)actual != phase) return 0;

    psw = irq_disable();
    /* C6272_1 REG.03 mirrors MSG, C/D and I/O in every phase. */
    king_write_raw(3, (bus_lines() >> 2) & 7u);
    data = king_read_raw(0);
    king_write_raw(1, 0x10);             /* ACK */
    irq_restore(psw);

    int released = bus_wait(BUS_REQ, 0);
    king_write(1, 0);

    if (!released) return -1;
    *byte = (uint8_t)data;
    return 1;
}

static uint32_t drive_data_in(uint8_t *buffer, uint32_t capacity)
{
    uint32_t count = 0;

    while (count < capacity && drive_byte_in(SCSI_PHASE_DATA_IN, buffer + count) == 1)
    {
        count++;
    }
    return count;
}

/* The status byte and the message byte behind it; -1 for none. */
static int drive_status(void)
{
    uint8_t status;
    uint8_t message;

    if (drive_byte_in(SCSI_PHASE_STATUS, &status) != 1)
    {
        return -1;
    }
    if (drive_byte_in(SCSI_PHASE_MESSAGE_IN, &message) != 1 || message != 0 ||
        !bus_wait(BUS_BSY | BUS_SEL, 0))
    {
        return -1;
    }
    king_write(3, 0);
    return status;
}

/* To BUS FREE: whatever the drive still has to say is read and dropped. */
static void drive_drain(void)
{
    const uint32_t start = Rainbow_FieldCount();
    const uint16_t timer = timer_read_control();
    uint8_t ignored;
    /* CPU reads of DATA IN with the fast sound timer stopped (libgamefx eris/cd.h). */
    if (timer & 1u) timer_write_control((uint16_t)(timer & ~1u));
    for (uint32_t i = 0; i < 0x80004u; i++)
    {
        scsi_phase phase = requested_phase(SPINS_SHORT);
        if (phase != SCSI_PHASE_DATA_IN && phase != SCSI_PHASE_STATUS &&
            phase != SCSI_PHASE_MESSAGE_IN) break;
        if (drive_byte_in(phase, &ignored) != 1) break;
        if (!(i & 255u) && Rainbow_FieldCount() - start >= DRAIN_FIELDS) break;
    }
    timer_write_control(timer);
}

/* Phase lines may change while REQ is down. Only a complete GOOD reply
   followed by COMMAND COMPLETE and bus release can publish a bank. */
static int drive_finish(uint32_t spins)
{
    return requested_phase(spins) == SCSI_PHASE_STATUS ? drive_status() : -1;
}

/* The sense key of the last CHECK CONDITION (NEC SCSICMD 1-8), -1 when
   the drive did not say. */
static int request_sense(void)
{
    static const uint8_t cdb[6] = { SCSI_CMD_REQUEST_SENSE, 0, 0, 0, 18, 0 };
    uint8_t sense[18];
    uint32_t got = 0;
    int key = -1;
    if (drive_command(cdb, 6))
    {
        got = drive_data_in(sense, sizeof sense);
        if (drive_finish(SPINS_LONG) == 0 && got >= 3u) key = sense[2] & 0x0F;
    }
    drive_drain();
    return key;
}

/*
 * eris_scsi_finish_dma's register walk without its drain: REG.0B EN = 0
 * (disarm), 5380 MODE 3 -> 1 -> 0 (the S.DMA release), REG.03 = 0. The status
 * and message bytes that follow are read a byte at a time, interrupts on.
 */
static void dma_disarm(void)
{
    king_write_raw(0x0B, 0);
    (void)king_read_raw(0x0B);
    king_write_raw(0x02, 3);
    king_write_raw(0x02, 1);
    king_write_raw(0x02, 0);
    king_write_raw(0x03, 0);
    (void)king_read_raw(7);
}

/* --------------------------------------------------------------- KRAM I/O */

static void kram_poke(uint32_t cursor, uint16_t value)
{
    const int psw = irq_disable();

    king_set_kram_write(cursor, 1);
    king_kram_write(value);
    irq_restore(psw);
}

static uint16_t kram_peek(uint32_t cursor)
{
    const int psw = irq_disable();
    uint16_t value;

    king_set_kram_read(cursor, 1);
    value = king_kram_read();
    irq_restore(psw);
    return value;
}

void Disc_KramToRam(uint8_t *dst, uint32_t word, int page, uint32_t bytes)
{
    const uint32_t page_bit = page ? 0x80000000u : 0u;
    int psw;

    psw = irq_disable();
    king_set_kram_read(page_bit | word, 1);
    irq_restore(psw);

    /* The data register is selected once inside; the field interrupt puts the
       select back, so this stream may run with interrupts on. */
    king_kram_read_bytes(dst, bytes);
}

/* ----------------------------------------------------------------- reads */

/* The words of one block as the drive is set to send them (Disc_SetBlock). */
static uint32_t g_block_words = SECTOR_WORDS;

/* C6272_2 3.3.4, using the arm/retire sequence of the Hudson driver
   (libgamefx hudson_arm, FE_game F05/G17). The IRQ owns the END read.
   Polling KING status in the foreground could consume a raster interrupt. */
#define GROUP 8u
#define REPAIR_TRIES 4u
enum { DMA_IDLE, DMA_ACTIVE, DMA_END, DMA_ABORT };
static volatile int dma_state;
static int check_block;      /* the block length may have been lost: MODE SENSE before the next READ */
static int resetting;        /* the drive was reset or not ready: TEST UNIT READY before the next READ */
volatile uint32_t g_disc_repairs;
volatile uint32_t g_disc_resets;     /* bus resets: a drive still busy after COMMAND_FIELDS */
volatile uint32_t g_disc_checks;     /* CHECK CONDITIONs on READ */
volatile uint32_t g_disc_slow;       /* counted transfers that took more than 16 fields */
volatile uint32_t g_disc_media;      /* reads the disc itself failed: MEDIUM ERROR or groups still bad after REPAIR_TRIES */
static int media_fault;              /* ...since Disc_MediaFault last asked */
volatile int32_t g_disc_retry = -1;  /* the drive's retry count as MODE SENSE read it back (-1: not read) */
static uint32_t patience = GROUP_FIELDS;
static int timed_out;                /* the last group outlasted a short patience */

void Disc_SetPatience(uint32_t fields)
{
    patience = fields && fields < GROUP_FIELDS ? fields : GROUP_FIELDS;
}

int Disc_MediaFault(void)
{
    const int was = media_fault;
    media_fault = 0;
    return was;
}

void Disc_DmaEnd(void)
{
    (void)king_read_raw(0x0B);
    if (dma_state == DMA_ACTIVE) dma_state = DMA_END;
}

void Disc_ScsiIrq(void)
{
    /* A phase mismatch or bus reset can precede DMA END on a short
       read. C6272_1 REG.B: release DMA before touching REG.0..7, or
       REG.7 itself can wait on a transfer which will never finish. */
    if (dma_state == DMA_ACTIVE)
    {
        king_write_raw(0x0B, 0);
        dma_state = DMA_ABORT;
    }
    (void)king_read_raw(7);
}

static void arm(uint32_t word, uint32_t words)
{
    int psw = irq_disable();
    king_write_raw(3, 1);
    king_write_raw(1, 0);
    king_write_raw(2, 2);
    (void)king_read_raw(0x0B);
    dma_state = DMA_ACTIVE;
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.w %1, 0x604[r0]\n\t"
                      "out.h %2, 0x600[r0]\n\tout.w %3, 0x604[r0]"
                      : : "r"(9), "r"(word), "r"(10), "r"(2u * words + 1u) : "memory");
    king_write_raw(0x0B, 3);
    king_write_raw(7, 0);
    irq_restore(psw);
}

static int retire(void)
{
    uint32_t spins = SPINS_LONG;
    unsigned late = 0;
    const uint32_t start = Rainbow_FieldCount();
    uint32_t offered_since = 0;
    int offered = 0;
    while (dma_state == DMA_ACTIVE)
    {
        /* Phase lines can float between bytes. Only count consecutive
           polls of BUS FREE or a different requested phase. */
        const unsigned lines = bus_lines();
        const int data_in = (lines & BUS_BSY) && (lines & 0x1Cu) == 4u;
        if (!(lines & BUS_BSY) || ((lines & BUS_REQ) && !data_in))
        {
            if (++late > 64u) break;
        }
        else late = 0;
        if (!--spins) break;
        if (spins & 255u) continue;
        idle();
        /* While the drive holds DATA IN with REQ low it is still reading
           (or retrying a sector): wait for it, up to GROUP_FIELDS. A byte it
           offers that the engine never takes means the engine has stopped. */
        const uint32_t now = Rainbow_FieldCount();
        if (now - start >= patience)
        {
            timed_out = patience < GROUP_FIELDS;
            break;
        }
        if (data_in && (lines & BUS_REQ))
        {
            if (!offered)
            {
                offered = 1;
                offered_since = now;
            }
            else if (now - offered_since >= STUCK_FIELDS) break;
        }
        else offered = 0;
    }
    if (Rainbow_FieldCount() - start > 16u) g_disc_slow++;
    int psw = irq_disable();
    /* C6272_1 REG.0B: DMA END is set whatever DMA INT says, and reading it
       clears the interrupt. A completion whose interrupt was not taken still
       counts. */
    if (dma_state == DMA_ACTIVE && (king_read_raw(0x0B) & 1u)) dma_state = DMA_END;
    int ok = dma_state == DMA_END;
    if (ok) eris_scsi_seq_dma_next();
    else king_write_raw(0x0B, 0);
    dma_state = DMA_IDLE;
    irq_restore(psw);
    return ok;
}

/* Sum of prefix sums modulo 2^32, as in checks.py, carried across the
   pieces of a group that a layout puts in two places. Stream with IRQs on:
   the handler restores REG.0E and never touches the CPU read cursor. */
typedef struct { uint32_t sum, weighted; } Checksum;

static void checksum(Checksum *c, uint32_t cursor, uint32_t words)
{
    uint32_t sum = c->sum, weighted = c->weighted;
    int psw = irq_disable();
    king_set_kram_read(cursor, 1);
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"(14) : "memory");
    irq_restore(psw);
    while (words--)
    {
        unsigned value;
        __asm__ volatile ("in.h 0x604[r0], %0" : "=r"(value) : : "memory");
        sum += value;
        weighted += sum;
    }
    c->sum = sum;
    c->weighted = weighted;
}

/* ------------------------------------------------------------ layouts */

/* The read in flight: where its sectors go, and which of its groups are in
   and checked (bit g: the read's sectors 8g..8g+7). */
static struct
{
    const DiscPart *parts;
    unsigned count;
    uint32_t first;          /* the layout sector of the read's first sector */
    uint32_t sectors;
    uint32_t good;
    uint32_t prefix;         /* groups from the start all in and checked */
    DiscProgress progress;
    uint16_t *ram;           /* Disc_ReadToRam: layout sector s at ram + s * block words */
    uint32_t stage;          /* ...through two eight-sector places from this cursor */
} rd;

/* Layout sector s: its KRAM cursor (page bit 31 | word), and how many
   sectors from it on are laid out contiguously in the same part. */
static uint32_t where(uint32_t s, uint32_t *run)
{
    unsigned k = 0;

    if (rd.ram)
    {
        /* Groups alternate between the two staging places. */
        if (run) *run = GROUP - s % GROUP;
        return rd.stage + (((s / GROUP) & 1u) * GROUP + s % GROUP) * g_block_words;
    }

    while (k + 1u < rd.count && rd.parts[k + 1u].from <= s) k++;
    if (run)
    {
        *run = k + 1u < rd.count ? rd.parts[k + 1u].from - s : 0xFFFFu;
    }
    return (rd.parts[k].page ? 0x80000000u : 0u) |
           (rd.parts[k].word + (s - rd.parts[k].from) * g_block_words);
}

/* The words of read sectors from..from+n-1 (relative to the read) as runs
   that are contiguous in KRAM and inside one 128K-word half (the KING DMA
   address wraps inside one): calls run(cursor, words) for each, in order,
   until it returns 0. */
static int each_run(uint32_t from, uint32_t n, int (*run)(uint32_t cursor, uint32_t words, void *ctx), void *ctx)
{
    uint32_t done = 0;
    const uint32_t total = n * g_block_words;

    while (done < total)
    {
        const uint32_t s = from + done / g_block_words;
        const uint32_t within = done % g_block_words;
        uint32_t sectors;
        const uint32_t at = where(rd.first + s, &sectors) + within;
        uint32_t words = sectors >= 0xFFFFu ? total - done : sectors * g_block_words - within;

        if (words > total - done) words = total - done;
        if (words > 0x20000u - (at & 0x1FFFFu)) words = 0x20000u - (at & 0x1FFFFu);
        if (!run(at, words, ctx)) return 0;
        done += words;
    }
    return 1;
}

static int checksum_run(uint32_t cursor, uint32_t words, void *ctx)
{
    checksum((Checksum *)ctx, cursor, words);
    return 1;
}

/* Group g of the read (its sectors relative to the read) against its check. */
static int group_ok(unsigned g, uint32_t check)
{
    const uint32_t end = rd.sectors < (g + 1u) * GROUP ? rd.sectors : (g + 1u) * GROUP;
    Checksum c = { 0, 0 };

    if (rd.ram)
    {
        /* Out of its staging place into RAM, and checked there: what the
           reader gets is what was checked. */
        const uint32_t words = (end - g * GROUP) * g_block_words;
        uint16_t *dst = rd.ram + (rd.first + g * GROUP) * g_block_words;
        uint32_t sum = 0, weighted = 0;
        const int psw = irq_disable();

        king_set_kram_read(where(rd.first + g * GROUP, 0), 1);
        irq_restore(psw);
        king_kram_read_n(dst, words);
        for (uint32_t i = 0; i < words; i++)
        {
            sum += dst[i];
            weighted += sum;
        }
        return weighted == check;
    }
    (void)each_run(g * GROUP, end - g * GROUP, checksum_run, &c);
    return c.weighted == check;
}

/* Group g is in and checked: tell the reader how far the read is whole. */
static void group_good(unsigned g)
{
    const uint32_t groups = (rd.sectors + GROUP - 1u) / GROUP;
    const uint32_t before = rd.prefix;

    rd.good |= 1u << g;
    while (rd.prefix < groups && (rd.good >> rd.prefix & 1u)) rd.prefix++;
    if (rd.progress && rd.prefix != before)
    {
        const uint32_t n = rd.prefix * GROUP;
        rd.progress(rd.first + (n < rd.sectors ? n : rd.sectors));
    }
}

static void scsi_page(uint32_t cursor)
{
    const int psw = irq_disable();
    king_write_raw(0x0F, (king_read_raw(0x0F) & ~1u) | (cursor >> 31));
    irq_restore(psw);
}

/* Keep one READ(10) outstanding. Only inspect a group after DMA END.
   Finish the command even on corruption so a repair can use a short READ.
   A group the layout or a 128K-word half divides is two or more counted
   transfers, back to back as the groups themselves are. `base`: the group
   of the whole read that this one's first group is. */
typedef struct
{
    const uint32_t *checks;
    unsigned base, group, first;
    unsigned *bad;
} Receiving;

static int transfer(uint32_t cursor, uint32_t words, void *ctx)
{
    Receiving *r = (Receiving *)ctx;

    scsi_page(cursor);
    arm(cursor & 0x3FFFFu, words);
    if (r->checks && r->group && r->first)
    {
        /* The previous group, while this one's DMA runs. */
        if (group_ok(r->base + r->group - 1u, r->checks[r->group - 1u])) group_good(r->base + r->group - 1u);
        else *r->bad |= 1u << (r->group - 1u);
    }
    r->first = 0;
    return retire();
}

static int receive(uint32_t from, uint32_t sectors, const uint32_t *checks,
                   unsigned base, unsigned *bad)
{
    const uint32_t groups = (sectors + GROUP - 1u) / GROUP;
    Receiving r = { checks, base, 0, 0, bad };

    for (r.group = 0; r.group < groups; r.group++)
    {
        const uint32_t n = sectors - r.group * GROUP < GROUP ? sectors - r.group * GROUP : GROUP;

        r.first = 1;
        if (!each_run(from - rd.first + r.group * GROUP, n, transfer, &r))
        {
            return 0;
        }
#ifdef RAINBOW_TEST_BAD_DMA
        /* Flip an interior video bit once, leaving the sentinels intact. */
        static int injected;
        if (!injected && checks && sectors > 32 && r.group == 3)
        {
            const uint32_t at = where(from + r.group * GROUP, 0) + 100u;
            kram_poke(at, kram_peek(at) ^ 1u);
            injected = 1;
        }
#endif
    }
    if (checks && groups)
    {
        if (group_ok(base + groups - 1u, checks[groups - 1u])) group_good(base + groups - 1u);
        else *bad |= 1u << (groups - 1u);
    }
    return 1;
}

/* MODE SELECT can succeed during drive initialization, while READ
   still returns CHECK CONDITION. Don't spend the movie's retries then.
   Poll TEST UNIT READY at intervals, with the raster IRQ still live. */
static int drive_ready(void)
{
    static const uint8_t cdb[6] = { SCSI_CMD_TEST_UNIT_READY, 0, 0, 0, 0, 0 };
    uint32_t start = Rainbow_FieldCount();
    do
    {
        if (drive_command(cdb, 6))
        {
            int status = drive_finish(SPINS_LONG);
            if (!status) return 1;
            if (status == 2) (void)request_sense();
        }
        drive_drain();
        Rainbow_WaitFields(6);
    }
    while (Rainbow_FieldCount() - start < COMMAND_FIELDS);
    return 0;
}

/* MODE SENSE, as the BIOS's Photo CD probe asks it (page 0Eh, 12 bytes: the
   header and the block descriptor): 1 when the drive still reads `bytes`
   blocks at density 81h, 0 when it does not, -1 when it did not answer. */
static int block_is(uint32_t bytes)
{
    static const uint8_t cdb[6] = { SCSI_CMD_MODE_SENSE6, 0, 0x0E, 0, 12, 0 };
    const uint16_t timer = timer_read_control();
    uint8_t d[12];
    uint32_t got = 0;
    int status = -1;

    if (timer & 1u) timer_write_control((uint16_t)(timer & ~1u));
    if (drive_command(cdb, 6))
    {
        if (requested_phase(SPINS_LONG) == SCSI_PHASE_DATA_IN) got = drive_data_in(d, sizeof d);
        status = drive_finish(SPINS_LONG);
        if (status == 2) (void)request_sense();
    }
    drive_drain();
    timer_write_control(timer);
    if (status != 0 || got < 12u || d[3] < 8u) return -1;
    return (bytes == SECTOR_BYTES || d[4] == 0x81) &&
           (((uint32_t)d[9] << 16) | ((uint32_t)d[10] << 8) | d[11]) == bytes;
}

/* Put the movie block length back only when the drive lost it. A MODE
   SELECT for every CHECK CONDITION could feed itself: on a console the
   first READ after a MODE SELECT has been seen to fail (FE_game
   PCFX-SCSI-TEST.md, B01 after A14). */
static int keep_block(void)
{
    const uint32_t bytes = 2u * g_block_words;
    const int now = block_is(bytes);

    if (now == 1)
    {
        check_block = 0;
        return 1;
    }
    return Disc_SetBlock(bytes);
}

/* What a CHECK CONDITION on READ asks of the next one. */
static void read_check(void)
{
    const int key = request_sense();

    g_disc_checks++;
    if (key == SENSE_MEDIUM_ERROR)
    {
        media_fault = 1;
        g_disc_media++;
    }
    if (key < 0 || key == SENSE_NOT_READY || key == SENSE_UNIT_ATTENTION) resetting = 1;
    if (key < 0 || key == SENSE_UNIT_ATTENTION || key == SENSE_ILLEGAL_REQUEST) check_block = 1;
}

/* A normal CHECK CONDITION or a checksum failure needs no bus reset.
   A drive still busy with the failed command lets go of the bus once it is
   done: wait for that, taking what it still sends. Only a drive busy for
   COMMAND_FIELDS is reset, and it is then waited for and its block length
   checked before any DMA (a reset restores the defaults, SCSICMD 1-17). */
static int recover_read(void)
{
    const uint32_t start = Rainbow_FieldCount();
    /* A drive kept past a short patience is still retrying: reset it now. */
    const uint32_t limit = timed_out ? 6u : COMMAND_FIELDS;

    if (timed_out)
    {
        media_fault = 1;
        g_disc_media++;
        timed_out = 0;
    }
    drive_drain();
    while (bus_lines() & (BUS_BSY | BUS_SEL))
    {
        if (Rainbow_FieldCount() - start >= limit)
        {
            eris_cd_reset();
            g_disc_resets++;
            resetting = check_block = 1;
            return 1;
        }
        if (bus_lines() & BUS_REQ) drive_drain();
        idle();
    }
    return 0;
}

/* Reads that kept failing although the drive answered: the second time in a
   row with no good read between, reset the bus. A bus that a CPU read under
   a fast timer interrupt poisoned answers every command at once and wrongly
   until a reset, and only a reset brings it back (pcfxemu
   docs/king-pio-read-erratum.md, console probe 027). */
static unsigned recoveries;

void Disc_Recover(void)
{
    const int reset = recover_read();
    if (++recoveries >= 2u || reset)
    {
        recoveries = 0;
        if (!reset)
        {
            eris_cd_reset();
            g_disc_resets++;
        }
    }
    resetting = check_block = 1;
}

/* Reads the layout's sectors from..from+sectors-1 (at `lba`) into the
   places rd says. `base`: the group of the whole read that `from` starts. */
static int read_blocks(uint32_t lba, uint32_t from, uint32_t sectors,
                       const uint32_t *checks, unsigned base, unsigned *bad)
{
    static uint16_t salt;
    /* The data may hold any value, the sentinel included: it changes with
       every read, so a retry cannot fail on the same match. */
    const uint16_t sentinel = (uint16_t)(0x5AA5u ^ lba ^ (salt += 0x9E37u));
    uint32_t last_word;
    uint8_t cdb[10];
    uint32_t k;
    scsi_phase phase = SCSI_PHASE_ILLEGAL;
    unsigned saved_pages;
    int psw;
    int status;

    if (sectors == 0)
    {
        return 0;
    }
    /* A part may not run past its page. */
    for (k = 0; k < sectors; )
    {
        uint32_t run;
        const uint32_t at = where(from + k, &run) & 0x3FFFFu;
        if (run > sectors - k) run = sectors - k;
        if (at + run * g_block_words > 0x40000u)
        {
            return 0;
        }
        k += run;
    }
    last_word = where(from + sectors - 1u, 0) + g_block_words - 1u;

    if (resetting)
    {
        if (!drive_ready()) return 0;
        resetting = 0;
    }
    if (check_block && !keep_block()) return 0;

    /* A sentinel pair in the first two words of every sector and in the last
       two: a short transfer leaves a pair standing. Data matches a pair once
       in 2^32. */
    for (k = 0; k < sectors; k++)
    {
        const uint32_t at = where(from + k, 0);
        kram_poke(at, sentinel);
        kram_poke(at + 1u, (uint16_t)~sentinel);
    }
    kram_poke(last_word - 1u, sentinel);
    kram_poke(last_word, (uint16_t)~sentinel);

    for (k = 0; k < 10; k++)
    {
        cdb[k] = 0;
    }
    cdb[0] = SCSI_CMD_READ10;
    cdb[2] = (uint8_t)(lba >> 24);
    cdb[3] = (uint8_t)(lba >> 16);
    cdb[4] = (uint8_t)(lba >> 8);
    cdb[5] = (uint8_t)lba;
    cdb[7] = (uint8_t)(sectors >> 8);
    cdb[8] = (uint8_t)sectors;

    if (!drive_command(cdb, 10))
    {
        recover_read();
        return 0;
    }

    phase = requested_phase(SPINS_LONG);
    if (phase != SCSI_PHASE_DATA_IN)
    {
        if (phase == SCSI_PHASE_STATUS && drive_status() == 2) read_check();
        recover_read();
        return 0;
    }

    psw = irq_disable();
    saved_pages = king_read_raw(0x0F);
    irq_restore(psw);

    int ok = receive(from, sectors, checks, base, bad);

    /* Restore only SCP. The field IRQ may have changed RAP during DMA. */
    psw = irq_disable();
    dma_disarm();
    king_write_raw(0x0F, (king_read_raw(0x0F) & ~1u) | (saved_pages & 1u));
    irq_restore(psw);

    status = drive_finish(ok ? SPINS_LONG : SPINS_SHORT);
    if (status == 2) read_check();
    if (!ok || status != 0)
    {
        recover_read();
        return 0;
    }

    for (k = 0; k < sectors; k++)
    {
        const uint32_t at = where(from + k, 0);
        if (kram_peek(at) == sentinel && kram_peek(at + 1u) == (uint16_t)~sentinel)
        {
            return 0;
        }
    }
    if (kram_peek(last_word - 1u) == sentinel &&
        kram_peek(last_word) == (uint16_t)~sentinel)
    {
        return 0;
    }
    recoveries = 0;
    return 1;
}

static void lay_out(const DiscPart *parts, unsigned count, uint32_t first, uint32_t sectors,
                    DiscProgress progress)
{
    rd.parts = parts;
    rd.count = count;
    rd.first = first;
    rd.sectors = sectors;
    rd.good = 0;
    rd.prefix = 0;
    rd.progress = progress;
    rd.ram = 0;
}

int Disc_ReadToKram(uint32_t lba, uint32_t word, uint32_t sectors, int page)
{
    const DiscPart part = { 0, word, (uint32_t)page };

    lay_out(&part, 1, 0, sectors, 0);
    return read_blocks(lba, 0, sectors, 0, 0, 0);
}

/* The read rd describes, damaged groups read again. */
static int read_laid_out(uint32_t lba, uint32_t first, uint32_t sectors, const uint32_t *checks)
{
    unsigned bad = 0;

    if (!read_blocks(lba, first, sectors, checks, 0, &bad)) return 0;
    for (unsigned i = 0; bad; )
    {
        while (!(bad & 1u))
        {
            bad >>= 1;
            i++;
        }
        /* Preserve verified neighbors across repeated bad payloads.
           Combine adjacent damaged groups into a single seek. */
        unsigned groups = 1;
        while (bad & (1u << groups)) groups++;
        uint32_t offset = i * GROUP;
        uint32_t n = sectors - offset;
        if (n > groups * GROUP) n = groups * GROUP;
        unsigned again;
        /* With the data elsewhere too, one more read here, then there. */
        const unsigned repairs = patience < GROUP_FIELDS ? 1u : REPAIR_TRIES;
        for (unsigned attempt = 0; attempt < repairs; attempt++)
        {
            again = 0;
            if (!read_blocks(lba + offset, first + offset, n, checks + i, i, &again)) return 0;
            if (!again) break;
        }
        if (again)
        {
            media_fault = 1;
            g_disc_media++;
            return 0;
        }
        g_disc_repairs += groups;
        bad >>= groups;
        i += groups;
    }
    return 1;
}

int Disc_ReadLaidOut(uint32_t lba, uint32_t first, uint32_t sectors,
                     const DiscPart *parts, unsigned count,
                     const uint32_t *checks, DiscProgress progress)
{
    lay_out(parts, count, first, sectors, progress);
    return read_laid_out(lba, first, sectors, checks);
}

int Disc_ReadToRam(uint32_t lba, uint32_t first, uint32_t sectors, uint32_t stage,
                   uint16_t *ram, const uint32_t *checks, DiscProgress progress)
{
    int ok;

    if (!checks || (first % GROUP) != 0)
    {
        return 0;
    }
    lay_out(0, 0, first, sectors, progress);
    rd.ram = ram;
    rd.stage = stage;
    ok = read_laid_out(lba, first, sectors, checks);
    rd.ram = 0;
    return ok;
}

int Disc_ReadVerified(uint32_t lba, uint32_t word, uint32_t sectors, int page, const uint32_t *checks)
{
    const DiscPart part = { 0, word, (uint32_t)page };

    return Disc_ReadLaidOut(lba, 0, sectors, &part, 1, checks, 0);
}

/* ------------------------------------------------------------------- TOC */

/* A short command whose answer comes in DATA IN; the byte count, 0 on any
   failure. A CHECK CONDITION (a drive's UNIT ATTENTION after a disc change)
   is cleared by REQUEST SENSE so the retry can go through. */
static uint32_t drive_short_command(const uint8_t *cdb, int length, uint8_t *buffer, uint32_t capacity)
{
    const uint16_t timer = timer_read_control();
    uint32_t got = 0;
    int status;

    /* The interval timer off for the command (a fast timer interrupt during a
       CPU-driven DATA IN poisons the bus on a console: libgamefx eris/cd.h). */
    if (timer & 1u)
    {
        timer_write_control((uint16_t)(timer & ~1u));
    }

    if (drive_command(cdb, length))
    {
        if (requested_phase(SPINS_LONG) == SCSI_PHASE_DATA_IN)
        {
            got = drive_data_in(buffer, capacity);
        }
        status = drive_finish(SPINS_LONG);
        if (status == 2)                       /* CHECK CONDITION */
        {
            (void)request_sense();
            got = 0;
        }
        else if (status != 0)
        {
            got = 0;
        }
    }
    drive_drain();

    timer_write_control(timer);
    return got;
}

/*
 * READ TOC, MSF addresses (as the BIOS asks), every track at once: the drive
 * builds the whole list including the lead-out (AA) and cuts it to the
 * allocation length, so it is asked once with room for 99 tracks. The whole
 * list is checked before any of it is believed (FE_game pfx_cd.c).
 */
static int toc_attempt(void)
{
    static const uint8_t cdb[10] = { SCSI_CMD_READ_TOC, 2, 0, 0, 0, 0, 0, 0x03, 0x24, 0 };
    uint8_t *b = g_toc_buffer;
    uint32_t got;
    uint32_t previous = 0;
    int first;
    int last;
    int track;
    int count = 0;
    int audio_after_data = 0;

    got = drive_short_command(cdb, 10, b, sizeof g_toc_buffer);
    if (got < 4u || got != 2u + ((uint32_t)b[0] << 8) + b[1])
    {
        return 0;
    }

    first = b[2];
    last = b[3];
    if (first == 0 || last > 99 || first > last || got != 4u + 8u * (uint32_t)(last - first + 2))
    {
        return 0;
    }

    for (track = first; track <= last + 1; track++)
    {
        const uint8_t *d = b + 4 + 8 * (track - first);
        const uint32_t msf = ((uint32_t)d[5] * 60u + d[6]) * 75u + d[7];

        if (d[2] != (track > last ? 0xAA : track) || d[5] > 99 || d[6] >= 60 || d[7] >= 75 ||
            msf < 150u || msf <= previous)
        {
            return 0;
        }
        previous = msf;
        if (track > last)
        {
            break;
        }

        if (d[1] & 4u)                         /* control bit 2: a data track */
        {
            if (audio_after_data || count == MAX_DATA_TRACKS)
            {
                return 0;
            }
            g_data_tracks[count++] = msf - 150u;
        }
        else if (count)
        {
            audio_after_data = 1;
        }
    }
    return count;
}

int Disc_DataTracks(const uint32_t **lbas)
{
    int tries;

    /* A TOC that could not be read is asked for again next time: a boot
       that met a slow drive must not be stuck without the movie track. */
    if (!g_toc_read || !g_data_track_count)
    {
        g_toc_read = 1;
        g_data_track_count = 0;
#ifdef RAINBOW_TEST_NO_TOC
        tries = 3;   /* test build (make EXTRA=-DRAINBOW_TEST_NO_TOC): the fallback path */
#else
        tries = 0;
#endif
        for (; tries < 3 && g_data_track_count == 0; tries++)
        {
            g_data_track_count = toc_attempt();
        }
    }
    if (lbas)
    {
        *lbas = g_data_tracks;
    }
    return g_data_track_count;
}

/* ------------------------------------------------------------ block size */

/* DATA OUT a byte at a time, the handshake of FE_game's Form 2 reads
   (pfx_cd.c f2_data_out, F01-F05 passed on a console 2026-12-03): the
   expected phase is DATA OUT (all lines low), then for each byte: REQ, the
   data register, ACK with the data valid, REQ low, ACK low. 1 = all sent. */
static int drive_data_out(const uint8_t *data, int length)
{
    int i = 0;

    king_write(3, 0);
    while (i < length)
    {
        int psw;
        if (requested_phase(SPINS_SHORT) != SCSI_PHASE_DATA_OUT) break;
        psw = irq_disable();
        king_write_raw(0, data[i]);
        king_write_raw(1, 0x11);
        irq_restore(psw);
        if (!bus_wait(BUS_REQ, 0))
        {
            break;
        }
        king_write(1, 1);
        i++;
    }
    king_write(1, 0);
    king_write(3, 0);
    return i == length;
}

/* MODE SELECT(6), PF = 0, the NEC list (SCSICMD 4: ten bytes, byte 4 XA SH
   0 0 0 EC EJ, byte 9 the retry count), then MODE SENSE page 0 for what the
   drive kept: its retry count, -1 if it did not say. The PF = 1 select that
   follows sets the block length the movies are read with. */
static int set_retries(unsigned retries)
{
    static const uint8_t sense_cdb[6] = { SCSI_CMD_MODE_SENSE6, 0, 0, 0, 10, 0 };
    const uint8_t cdb[6] = { SCSI_CMD_MODE_SELECT6, 0, 0, 0, 10, 0 };
    const uint8_t list[10] = { 0, 0, 0, 0, 0xC1, 0, 0, 0, 0, (uint8_t)(retries & 15u) };
    uint8_t d[10];
    uint32_t got = 0;
    int status;

    for (int tries = 0; tries < 2; tries++)
    {
        status = -1;
        if (drive_command(cdb, 6) && requested_phase(SPINS_LONG) == SCSI_PHASE_DATA_OUT &&
            drive_data_out(list, 10))
        {
            status = drive_finish(SPINS_LONG);
        }
        drive_drain();
        if (status == 0) break;
        if (status == 2) (void)request_sense();
    }
    status = -1;
    if (drive_command(sense_cdb, 6))
    {
        if (requested_phase(SPINS_LONG) == SCSI_PHASE_DATA_IN) got = drive_data_in(d, sizeof d);
        status = drive_finish(SPINS_LONG);
        if (status == 2) (void)request_sense();
    }
    drive_drain();
    return status == 0 && got == 10u ? (int)(d[9] & 15u) : -1;
}

int Disc_SetBlock(uint32_t bytes)
{
    const uint16_t timer = timer_read_control();
    /* MODE SELECT(6), PF = 1: a 4-byte header and one block descriptor,
       density 81h (CD-ROM XA; 00h does not take 2324) and the block length.
       2048 puts the drive's defaults back (a parameter list of length 0). */
    uint8_t cdb[6] = { SCSI_CMD_MODE_SELECT6, 0x10, 0, 0, 12, 0 };
    uint8_t list[12] = { 0, 0, 0, 8, 0x81, 0, 0, 0, 0, 0, 0, 0 };
    int status = -1;
    int tries;

    if (bytes == SECTOR_BYTES)
    {
        cdb[1] = 0;
        cdb[4] = 0;
    }
    list[9] = (uint8_t)(bytes >> 16);
    list[10] = (uint8_t)(bytes >> 8);
    list[11] = (uint8_t)bytes;
    if (timer & 1u)
    {
        timer_write_control((uint16_t)(timer & ~1u));
    }
    if (bytes != SECTOR_BYTES && patience < GROUP_FIELDS)
    {
        g_disc_retry = set_retries(DRIVE_RETRIES);
    }
    for (tries = 0; tries < 3 && status != 0; tries++)
    {
        status = -1;
        if (drive_command(cdb, 6))
        {
            scsi_phase phase = requested_phase(SPINS_LONG);
            if (phase == SCSI_PHASE_STATUS ||
                (phase == SCSI_PHASE_DATA_OUT && cdb[4] && drive_data_out(list, 12)))
            {
                status = drive_finish(SPINS_LONG);
                if (phase == SCSI_PHASE_STATUS && cdb[4] && status == 0) status = -1;
            }
        }
        drive_drain();
        if (status == 2)
        {
            /* UNIT ATTENTION from a reset or a disc change: clear it, retry. */
            (void)request_sense();
        }
    }
    timer_write_control(timer);
    if (status != 0)
    {
        return 0;
    }
    g_block_words = bytes / 2u;
    check_block = 0;
    return 1;
}

uint32_t Disc_BlockWords(void)
{
    return g_block_words;
}

/* -------------------------------------------------------------- locating */

static int probe(uint32_t lba, DiscSectorCheck check, uint8_t *sector, uint32_t scratch_word, int scratch_page)
{
    if (!Disc_ReadToKram(lba, scratch_word, 1, scratch_page))
    {
        return 0;
    }
    Disc_KramToRam(sector, scratch_word, scratch_page, SECTOR_BYTES);
    return check(sector);
}

uint32_t Disc_Locate(uint32_t linked_lba, DiscSectorCheck check, uint8_t *sector,
                     uint32_t scratch_word, int scratch_page, DiscFoundBy *found_by)
{
    static const int32_t around[] = { -150, 150, -300, 300, -1, 1 };
    const uint32_t *tracks;
    uint32_t candidate;
    unsigned i;

    *found_by = DISC_FOUND_NONE;

    /* 0. A track of its own: the data at the start of a data track behind the
          program's (a Form 2 track; linked_lba 0). */
    if (!linked_lba)
    {
        int count = Disc_DataTracks(&tracks);

        for (i = 1; i < (unsigned)count; i++)
        {
            if (probe(tracks[i], check, sector, scratch_word, scratch_page))
            {
                *found_by = DISC_FOUND_TOC;
                return tracks[i];
            }
        }
        return 0;
    }

    /* 1. The drive's TOC: the data sits at the same offset into the first
          data track as it did in the build. */
    if (Disc_DataTracks(&tracks) > 0 && linked_lba >= g_linked_track_lba)
    {
        candidate = tracks[0] + (linked_lba - g_linked_track_lba);
        if (probe(candidate, check, sector, scratch_word, scratch_page))
        {
            *found_by = DISC_FOUND_TOC;
            return candidate;
        }
    }

    /* 2. The LBA the program was linked with. */
    if (probe(linked_lba, check, sector, scratch_word, scratch_page))
    {
        *found_by = DISC_FOUND_LINKED;
        return linked_lba;
    }

    /* 3. A 2-second gap more or less in front of it. */
    for (i = 0; i < sizeof around / sizeof around[0]; i++)
    {
        candidate = linked_lba + (uint32_t)around[i];
        if ((int32_t)candidate >= 0 && probe(candidate, check, sector, scratch_word, scratch_page))
        {
            *found_by = DISC_FOUND_SEARCH;
            return candidate;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ init */

void Disc_Init(uint32_t linked_track_lba)
{
    g_linked_track_lba = linked_track_lba;
    g_toc_read = 0;
    g_data_track_count = 0;

    /* The BIOS hands over with the drive idle right after it read the boot
       program: only a busy bus is reset (a reset makes the drive hold UNIT
       ATTENTION, and the first read then pays a long retry). */
    eris_cd_bus_settle();
    if (eris_scsi_get_phase() != SCSI_PHASE_BUS_FREE)
    {
        eris_cd_reset();
        resetting = check_block = 1;
    }

    /* Nothing of the BIOS's left running: the DMA engine off, and subcode
       capture and its interrupt off (BIOS king_reset). C6272_1: SBCODE.I is
       only cleared by reading the subcode (REG.08 or the status's top
       byte), which a 16-bit status read does not do; a subcode interrupt
       left enabled would interrupt again at once, forever. */
    const int psw = irq_disable();
    king_write_raw(0x0B, 0);
    (void)king_read_raw(0x0B);
    king_write_raw(0x08, 0);
    (void)king_read_raw(0x08);
    irq_restore(psw);
}
