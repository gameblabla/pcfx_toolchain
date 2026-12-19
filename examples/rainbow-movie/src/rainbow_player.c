/*
 * rainbow_player.c - PC-FX RAINBOW movie player (see rainbow_player.h).
 *
 * Derived from the toolkit's examples/rainbow-movie player, itself ported
 * from the XenoSaga PC-FX port. Hardware facts: PCFX_Skills/pcfx-rainbow,
 * pcfx-kram-layout, pcfx-audio; DOCUMENTATION C6272 (KING), C6261 (TETSU).
 *
 * STREAMING
 * A movie (encode.py) is a header (chunk table and field table; the program
 * carries a copy) and chunks, on a separate movie track with
 * 2324-byte Form 2 or 2048-byte Mode 1 payloads. A chunk
 * holds as many pictures as their sizes allow (a hard picture takes more
 * bytes than an easy one) and at most 112 or 128 sectors respectively: its
 * sound (left, then right), then its field records.
 *
 * All of KRAM but the sound rings, two staging places and a scratch sector
 * is one read-ahead buffer, 0x6AF60 words (376 Form 2 sectors), used as a
 * ring; behind it, RAM holds 600 sectors more (see "the RAM read-ahead"):
 *
 *     page 0, words 0x00000..0x3FFFF    buffer places 0x00000..0x3FFFF
 *     page 1, words 0x00000..0x2AF5F    buffer places 0x40000..0x6AF5F
 *     page 1, words 0x2AF60..0x2F7FF    two eight-sector places for reads into RAM
 *     page 1, words 0x2F800..0x2FFFF    scratch sector (locate, keep-alive)
 *     page 1, words 0x30000..0x3FFFF    ADPCM rings, left and right
 *
 * Chunks go into it one after another, as soon as the place they need is
 * free: everything before the field records on screen is. The RAINBOW
 * read address and the KING DMA address both wrap inside a 128K-word half
 * (pcfxemu king.c), so a record lies in one half. A chunk crosses from one
 * half to the next (or the buffer's end to its start) only between sectors
 * of its sound; one that cannot starts in the next half. Pictures show as soon as their records are in and checked,
 * eight sectors at a time, not only once their chunk is whole: a drive that
 * stalls in the middle of a chunk costs the lead the buffer has built, not
 * the whole chunk's. Each chunk read has one of RB_SLOTS slots, by its
 * sequence number, which runs on from one movie into the one queued after.
 * A cold start keeps the picture on screen while it reads after it.
 *
 * PICTURE
 * TETSU 256 dots, interlaced, only the RAINBOW plane (and the VDC) shown. The
 * KING raster interrupt at line 2 re-arms one 14-block transfer per field, of
 * the record of the picture due, for the field's parity. The 14 strips (224
 * lines) start 8 rasters below a full field's, so the 8 lines above and below
 * the picture stay black and cost no data. Each four-field timing slot
 * ("picture" in the chunk and sound tables) contains two 29.97 Hz frames,
 * each with its own even and odd records. Movies start on an even field
 * and chained movies keep that parity. A held frame repeats both records.
 *
 * SOUND
 * ADPCM voice 0 left, voice 1 right, rate code 0 (525 samples a field), each
 * voice a ring of 32K words in KRAM page 1 (left 0x30000, right 0x38000). A
 * movie's sound is exactly 525 words a picture, so a queued movie's sound
 * written straight after the current one's starts in the field its picture 0
 * does. The rings keep running across the switch. A chunk's sound goes into
 * the rings once its first sectors are in. A picture that is not in in time
 * stops them; they start again from their first word, so the sound from
 * that picture on is moved there first.
 */
#include <stdint.h>
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/v810.h>
#include <pcfx/sound.h>
#include <eris/scsi.h>
#include <eris/cd.h>

#include "rainbow_player.h"
#include "rainbow_disc.h"

/* ------------------------------------------------------------- constants */

#define RB_RASTER_LINE          2u        /* the field interrupt's raster */
#define RB_TRANSFER_RASTER      14u       /* RAINBOW transfer start: 16 rasters before the picture, 8 below the field's top */
#define RB_TRANSFER_BLOCKS      14u       /* 14 strips of 16 lines = 224 of the 240 */
#define RB_FIELDS_PER_PICTURE   4u
#define RB_SOUND_PER_PICTURE    525u      /* words a channel */

#define RB_BUFFER_WORDS         0x6AF60u  /* the read-ahead buffer, places 0..0x6AF5F */
#define RB_STAGE_WORD           0x2AF60u  /* page 1: two eight-sector DMA places for reads into RAM, to 0x2F800 */
#define RB_RAM_SECTORS          648u      /* the RAM read-ahead, Form 2 sectors (1.51 MB): what is
                                             left below the BIOS work area at 0x1F0000 */
#define RB_RAM_WORDS            (RB_RAM_SECTORS * (RB_FORM2_BYTES / 2u))
#define RB_CACHED               32u       /* chunks in RAM at most */
#define RB_REWRITES             3u        /* tries to write one group into KRAM */
#define RB_RAM_DROPS            2u        /* RAM chunks dropped this often: straight into KRAM only */
#define RB_HALF_WORDS           0x20000u  /* a KING DMA wraps inside one */
#define RB_CHUNK_WORDS          0x20000u  /* 112 Form 2 sectors, 128 of 2048 bytes */
#define RB_SLOTS                16u       /* chunks read ahead at most */
#define RB_PARTS                2u        /* a chunk in at most two halves */
#define RB_MAX_PICTURES         20u       /* pictures a chunk (encode.py) */
#define RB_RING_WORDS           0x8000u   /* each ADPCM voice's ring, page 1 */
#define RB_RING_MARGIN          1024u
#define RB_SCRATCH_WORD         0x2F800u  /* page 1: locate and keep-alive sector, to 0x2FC8A in Form 2 */
#define RB_KEEP_ALIVE_FIELDS    80u       /* one maximum chunk, below motor idle at 90 */
#define RB_READ_TRIES           3
#define RB_COPY_AFTER_FIELDS    120u      /* a failed read this long: the drive fought the disc */
#define RB_PATIENCE_FIELDS      120u      /* with a copy: a group not in after this is given up */
#define RB_LOSE_FIELDS          90u       /* a picture held this long for a chunk that failed: skip it */
#define RB_SILENCE              0x0808u   /* ADPCM +step, -step: the level stays where it is */
#define RB_COPY_WORDS           512u
#define RB_FORM2_BYTES          2324u     /* Mode 2 Form 2 user data */
#define RB_PIECE_SECTORS        64u       /* 0.45 s; 24 cut the drive to ~110 a second */
#define RB_FADE_FIELDS          ((uint32_t)RAINBOW_FADE_FIELDS)
#define RB_RESUME_PICTURES      4u        /* in before a held movie goes on (40 fields) */
#define RB_RESUME_AGAIN         10u       /* ...when it was held a short while ago */
#define RB_RESUME_RECENT        240u      /* fields: "a short while" */

/* KING interrupt status bits (port 0x600 read) */
#define KING_IRQ_ADPCM          0x0400u
#define KING_IRQ_RASTER         0x0800u
#define KING_IRQ_SUBCODE        0x1000u
#define KING_IRQ_DMA_END        0x2000u
#define KING_IRQ_SCSI           0x4000u

/* KING registers */
#define KREG_PAGES              0x0F
#define KREG_RB_CONTROL         0x40
#define KREG_RB_ADDRESS         0x41
#define KREG_RB_START_RASTER    0x42
#define KREG_RB_BLOCKS          0x43
#define KREG_RASTER_IRQ         0x44
#define KREG_ADPCM_CONTROL      0x50
#define KREG_ADPCM_MODE_0       0x51
#define KREG_ADPCM_STATUS       0x53
#define KREG_ADPCM_START_0      0x58
#define KREG_ADPCM_END_0        0x59
#define KREG_ADPCM_HALF_0       0x5A
#define KREG_ADPCM_START_1      0x5C
#define KREG_ADPCM_END_1        0x5D
#define KREG_ADPCM_HALF_1       0x5E

/* ------------------------------------------------------------ the movies */

typedef struct
{
    uint32_t sector;          /* first sector, from the movie's start */
    uint16_t sectors;
    uint16_t pictures;
    uint32_t first_picture;
    uint32_t sound_words;     /* per channel */
} RainbowChunk;

typedef struct
{
    const uint32_t *checks;       /* 16 sums per chunk after the RAM field table */
    const RainbowChunk *chunks;
    const uint16_t *field_table;  /* RMV2: four offsets per slot, in 32-bit units */
    uint32_t pictures;
    uint32_t chunk_count;
    volatile uint32_t shown_chunk;  /* the chunk of the picture on screen (field interrupt) */
    uint32_t lba;
    int rate;                     /* ADPCM rate code; -1 = no sound */
    uint32_t seq;                 /* sequence number of chunk 0 */
    volatile uint32_t start_field; /* shifted by the IRQ during an underrun */
    volatile uint32_t sound_base; /* ring position (words, unwrapped) of its sound */
    uint32_t sound_words;         /* its sound, per channel */
    uint32_t next_chunk;          /* the next chunk to read */
    int live;                     /* its sound goes into the rings as it comes */
} Movie;

static Movie g_movie[2];

/* A chunk read or being read. Places count words through the buffer without
   wrapping (a place's word is place % RB_BUFFER_WORDS). Records are KRAM
   cursors: page in bit 31, word below. */
typedef struct
{
    volatile int32_t seq;            /* -1: free */
    volatile uint32_t ready;         /* sectors in and checked */
    volatile int sound;              /* its sound is in the rings */
    volatile int lost;               /* given up: its pictures keep the last one up, its sound is silence */
    uint32_t sectors;
    uint32_t sound_sectors;          /* the sectors holding its sound */
    uint32_t reserved_from;          /* cursor before half-boundary padding */
    uint32_t start, end;             /* its places */
    unsigned parts;
    DiscPart part[RB_PARTS];
    uint16_t need[RB_MAX_PICTURES];  /* sectors each picture needs in */
    uint32_t record[4u * RB_MAX_PICTURES];
    uint32_t place[4u * RB_MAX_PICTURES];
} Slot;

static Slot g_slot[RB_SLOTS];

/* -------------------------------------------- state shared with the interrupt */

volatile RainbowStats g_rainbow_stats;

static volatile uint32_t g_field_count;   /* every field since Rainbow_Init */
static volatile unsigned g_cur;           /* the slot on screen */
static volatile int g_running;            /* g_movie[g_cur] is shown (or about to be) */
static volatile int g_ended;              /* ...and has no pictures left or was stopped */
static volatile int g_next;               /* the other slot: 0 none, 1 loading, 2 armed */
static volatile int g_buffering;          /* holding a picture that is not in */
static volatile unsigned g_resume;        /* pictures to have in before going on */
static volatile uint32_t g_resumed_at;    /* the field the last hold ended */
static volatile uint32_t g_stall_picture; /* the picture held */
static volatile uint32_t g_hold_field;    /* the field the hold began */
static volatile int g_sound_fix;          /* the rings stopped: move the sound */
static volatile int g_sound_on;
static volatile int g_sound_start;        /* enable ADPCM with picture 0 (a cold start) */
static volatile uint32_t g_sound_play;    /* ring position of the picture on screen */
static volatile uint32_t g_switches;
static volatile int32_t g_shown_seq;              /* the chunk on screen, -1 none */
static volatile uint32_t g_record_word[2];        /* the record each parity shows (KRAM cursor) */
volatile uint32_t g_record_offset[2];             /* the same, words into its chunk or still (tests) */
static volatile unsigned g_count_phase;           /* g_field_count's low bit in even fields */
static volatile int g_have_record;
static volatile int g_keep_on;                    /* the picture on screen is in the buffer */
static volatile uint32_t g_keep;                  /* ...from this place */
static volatile uint32_t g_keep_end;              /* ...in the chunk or still ending here */
static volatile int g_plane_on;
static volatile int g_fade;                       /* 1 fading in, -1 out, 0 none */
static volatile uint32_t g_fade_start;            /* the fade's first field */
static volatile uint32_t g_last_picture_field;    /* the field the last new picture came */
static unsigned g_rainbow_page;                   /* the RAINBOW's page now (register 0x0F D12) */

/* main-loop state */
static uint32_t g_last_read_field;
static volatile int g_interruptible;      /* the game may stop the movie soon */
static int g_seeked;                      /* the drive waits at the queued movie */
static int g_initialised;
static int g_rate = 0;                    /* the rings' rate code */
static uint32_t g_cursor;                 /* the place the next chunk goes from */
static uint32_t g_sound_end;              /* ring position after the sound written */
static Movie *g_read_movie;               /* the chunk read now (on_progress) */
static uint32_t g_read_chunk;
static Slot *g_read_slot;
static uint16_t g_copy_buffer[RB_COPY_WORDS];
static uint16_t g_move_buffer[RB_RING_WORDS / 3u];
static uint8_t g_sector[2048] __attribute__((aligned(4)));

/* The RAM read-ahead: chunks read after those in KRAM, in sequence order,
   each at consecutive words of g_ram (positions count words without
   wrapping, like places). The first one is the next to go into KRAM. */
typedef struct
{
    Movie *m;
    uint32_t c;
    uint32_t at;                 /* position of its first word */
    uint32_t sectors;
    volatile uint32_t ready;     /* sectors in RAM and checked, from its start */
    uint32_t moved;              /* sectors written into KRAM and checked */
    int lost;                    /* given up on the disc: goes into KRAM as a lost chunk */
} Cached;

static uint16_t g_ram[RB_RAM_WORDS] __attribute__((aligned(4)));
static Cached g_cached[RB_CACHED];
static unsigned g_cached_first;
static unsigned g_cached_count;
static uint32_t g_ram_cursor;             /* position the next chunk goes from */
static Cached *volatile g_fetching;       /* the chunk being read into RAM */
static int g_cache_bad;                   /* a group would not go into KRAM: drop the RAM chunks */
static unsigned g_cache_drops;            /* ...how often; at RB_RAM_DROPS the RAM is not used again */
volatile uint32_t g_ram_chunks;           /* chunks that went into KRAM from RAM (tests) */
volatile uint32_t g_ram_rewrites;         /* groups written into KRAM again after a bad check */
volatile uint32_t g_ram_most;             /* most sectors held in RAM at once */

/* The title still: read into the buffer when it is to be shown, or ahead
   of that when the game asks (Rainbow_WantStill). */
static struct
{
    uint32_t lba, sectors, even_at, odd_at;
    const uint32_t *checks;
    int resident;
    int wanted;
    uint32_t place, end;
} g_still;

/* --------------------------------------------------------- KING and ports */

static inline void king_reg(unsigned reg, unsigned value)
{
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.h %1, 0x604[r0]"
                      : : "r"((uint16_t)reg), "r"((uint16_t)value) : "memory");
}

static inline void king_reg32(unsigned reg, uint32_t value)
{
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.w %1, 0x604[r0]"
                      : : "r"((uint16_t)reg), "r"(value) : "memory");
}

static inline unsigned king_in(unsigned reg)
{
    unsigned value;

    __asm__ volatile ("out.h %1, 0x600[r0]\n\tin.h 0x604[r0], %0"
                      : "=r"(value) : "r"((uint16_t)reg) : "memory");
    return value;
}

static inline unsigned king_status(void)
{
    unsigned value;

    __asm__ volatile ("in.h 0x600[r0], %0" : "=r"(value) : : "memory");
    return value;
}

static inline void king_select(unsigned reg)
{
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((uint16_t)reg) : "memory");
}

static inline void port_h(unsigned port, unsigned value)
{
    __asm__ volatile ("out.h %0, 0[%1]" : : "r"((uint16_t)value), "r"(port) : "memory");
}

static inline void port_b(unsigned port, unsigned value)
{
    __asm__ volatile ("out.b %0, 0[%1]" : : "r"((uint8_t)value), "r"(port) : "memory");
}

/* ----------------------------------------------------------------- places */

/* The KRAM cursor of a buffer place: page in bit 31. */
static uint32_t kram_at(uint32_t place)
{
    const uint32_t at = place % RB_BUFFER_WORDS;

    return at < 0x40000u ? at : 0x80000000u | (at - 0x40000u);
}

/* The place where the half holding `place` ends: the next half (or the
   buffer's start) begins there. */
static uint32_t half_end(uint32_t place)
{
    const uint32_t at = place % RB_BUFFER_WORDS;
    uint32_t end = (at | (RB_HALF_WORDS - 1u)) + 1u;

    if (end > RB_BUFFER_WORDS)
    {
        end = RB_BUFFER_WORDS;
    }
    return place - at + end;
}

/* `a` comes before `b`, counting places without wrapping. */
static int before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static uint32_t ring_word(int channel)
{
    return channel ? 0x38000u : 0x30000u;
}

static uint32_t read16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void adpcm_run(int on)
{
    king_reg(KREG_ADPCM_CONTROL, on ? (3u | ((unsigned)g_rate << 2)) : 0u);
}

static void show_plane(int on)
{
    tetsu_set_video_mode(TETSU_LINES_INTERLACED, 0, TETSU_DOTCLOCK_5MHz,
                         TETSU_COLORS_16, TETSU_COLORS_16, 1, 0, 0, 0, 0, 0, on);
    g_plane_on = on;
}

static void wait_fields(uint32_t count)
{
    const uint32_t start = g_field_count;

    while (g_field_count - start < count)
    {
    }
}

static Slot *slot_of(const Movie *m, uint32_t c)
{
    return &g_slot[(m->seq + c) % RB_SLOTS];
}

/* Picture p (of chunk c) can be shown: its records are in, and its sound. */
static int picture_in(const Movie *m, uint32_t c, uint32_t p)
{
    const Slot *s = slot_of(m, c);

    return s->seq == (int32_t)(m->seq + c) && (s->sound || m->rate < 0) &&
           s->ready >= s->need[p - m->chunks[c].first_picture];
}

/* Pictures p.. p+n-1 (to the movie's end) are all in. */
static int pictures_in(const Movie *m, uint32_t c, uint32_t p, uint32_t n)
{
    uint32_t end = p + n;

    if (end > m->pictures)
    {
        end = m->pictures;
    }
    for (; p < end; p++)
    {
        while (c + 1u < m->chunk_count && p >= m->chunks[c + 1u].first_picture)
        {
            c++;
        }
        if (!picture_in(m, c, p))
        {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ fades */

/* The HuC6261's back cellophane on the RAINBOW layer alone: each dot is
   A x movie + B x CCR, CCR black, so the movie dims while the VDC layer (the
   HUD and cards) stays at full brightness. A coefficient is n/8 of the
   colour component, separately for Y, U and V. The fades only use 1..8 (the
   manual calls 0 "cellophane off"); black itself is the plane switched off.
   The registers are taken at each line's HSYNC; the field interrupt writes
   them at raster 2, in the vertical blank, so a level never tears. */
static void tetsu_reg(unsigned reg, unsigned value)
{
    __asm__ volatile ("out.h %0, 0x300[r0]\n\tout.h %1, 0x304[r0]"
                      : : "r"(reg), "r"(value) : "memory");
}

/* y and c: the luma and chroma coefficients, 1..8; (8, 8) turns it off. */
static void cellophane(unsigned y, unsigned c)
{
    if (y >= 8u && c >= 8u)
    {
        tetsu_reg(0x0E, 0);
        return;
    }
    tetsu_reg(0x0D, 0x0088);                      /* black, as palette 0 */
    tetsu_reg(0x10, (y << 8) | (c << 4) | c);     /* 1A: the movie */
    tetsu_reg(0x11, 0x0111);                      /* 1B: times black */
    tetsu_reg(0x0E, 0x4000u | (1u << 12));        /* back cellophane, RAINBOW 1A/1B */
}

/* 0..256 smoothstep of num/den, clamped. */
static unsigned ease(int32_t num, int32_t den)
{
    int32_t x = num <= 0 ? 0 : num >= den ? 256 : (num * 256) / den;

    return (unsigned)((x * x * (768 - 2 * x)) >> 16);
}

/* Field i of a fade in (0..RB_FADE_FIELDS-1); a fade out runs it backwards.
   The light comes first and the colour blooms after it, over the last 70%:
   a fade out drains the colour to grey, then sinks the grey to black. */
static void fade_level(uint32_t i)
{
    const int32_t t = (int32_t)(i + 1u) * 100;             /* progress x 100 */
    const int32_t span = (int32_t)RB_FADE_FIELDS * 70;     /* 70% of the fade */
    const unsigned y = 1u + ((7u * ease(t, span) + 128u) >> 8);
    const unsigned c = 1u + ((7u * ease(t - (int32_t)RB_FADE_FIELDS * 30, span) + 128u) >> 8);

    cellophane(y, c);
}

static void show_plane(int on);

static void fade_step(void)
{
    const int32_t i = (int32_t)(g_field_count - g_fade_start);

    if (!g_fade || i < 0)
    {
        return;
    }
    if (i < (int32_t)RB_FADE_FIELDS)
    {
        fade_level(g_fade > 0 ? (uint32_t)i : RB_FADE_FIELDS - 1u - (uint32_t)i);
        return;
    }
    if (g_fade < 0)
    {
        /* Black: the plane off and nothing left to transfer. */
        show_plane(0);
        g_have_record = 0;
        g_keep_on = 0;
    }
    cellophane(8, 8);
    g_fade = 0;
}

/* ------------------------------------------------------ the field interrupt */

static void sound_stop_in_interrupt(void)
{
    if (g_sound_on)
    {
        adpcm_run(0);
        g_sound_on = 0;
    }
}

static void field_interrupt(void)
{
    /* Preserve the interrupted code's KING register select. */
    const unsigned status = king_status();
    unsigned parity;
    int switched = 0;

    if (status & KING_IRQ_ADPCM)
    {
        (void)king_in(KREG_ADPCM_STATUS);     /* rings raise none; a stray one is cleared */
    }
    if (status & KING_IRQ_SUBCODE)
    {
        /* Subcode capture is off (Disc_Init); a stray one is cleared by
           reading the subcode (C6272_1), or it would interrupt again at once
           and starve everything but this handler. */
        (void)king_in(0x08);
    }
    if (status & KING_IRQ_DMA_END)
    {
        Disc_DmaEnd();
    }
    if (status & KING_IRQ_SCSI)
    {
        Disc_ScsiIrq();
    }
    if (!(status & KING_IRQ_RASTER))
    {
        king_select(status & 0x7Fu);
        return;
    }

    /* C6272_1 LUSTER.I: clear RINT and read status again before rearming. */
    king_reg(KREG_RB_CONTROL, 0);
    (void)king_status();
    g_field_count++;
    parity = (unsigned)tetsu_get_field() & 1u;   /* 0 = even rows, 1 = odd rows */
    g_count_phase = (g_field_count ^ parity) & 1u;
    fade_step();

    if (g_running)
    {
        Movie *m = &g_movie[g_cur];
        int32_t field = (int32_t)(g_field_count - m->start_field);

        if (!g_ended && field >= (int32_t)(m->pictures * RB_FIELDS_PER_PICTURE))
        {
            g_ended = 1;
        }
        if (g_ended && g_next == 2 && (int32_t)(g_field_count - g_movie[g_cur ^ 1u].start_field) >= 0)
        {
            /* The queued movie takes over; its sound already follows in the rings. */
            g_cur ^= 1u;
            m = &g_movie[g_cur];
            field = (int32_t)(g_field_count - m->start_field);
            g_next = 0;
            g_ended = 0;
            g_switches++;
            g_rainbow_stats.seamless++;
            g_rainbow_stats.movies_played++;
            g_rainbow_stats.lba = m->lba;
            g_rainbow_stats.pictures = m->pictures;
            g_rainbow_stats.chunks = m->chunk_count;
            /* Game_Switch redraws the whole VDC map: run it after this
               field's RAINBOW transfer is armed, or it overruns raster 14
               and the new movie's first field shows black. */
            switched = 1;
        }
        if (g_ended && g_next != 2)
        {
            sound_stop_in_interrupt();         /* nothing follows in time */
        }
        if (!g_ended && field >= 0)
        {
            const uint32_t picture = (uint32_t)field / RB_FIELDS_PER_PICTURE;
            uint32_t c = m->shown_chunk;
            int go;

            /* Chunks hold as many pictures as their sizes let them. */
            while (c + 1u < m->chunk_count && picture >= m->chunks[c + 1u].first_picture)
            {
                c++;
            }

            /* A held movie goes on on an even field, with its sound moved
               to the rings' start and a few pictures in, so that one late
               sector does not hold it again at once. */
            go = picture_in(m, c, picture);
            if (go && g_buffering)
            {
                go = !parity && !g_sound_fix && pictures_in(m, c, picture, g_resume);
            }
            if (!go)
            {
                if (!g_buffering)
                {
                    g_buffering = 1;
                    g_hold_field = g_field_count;
                    g_stall_picture = picture;
                    g_sound_fix = m->rate >= 0;
                    g_resume = g_field_count - g_resumed_at < RB_RESUME_RECENT ?
                               RB_RESUME_AGAIN : RB_RESUME_PICTURES;
                    g_rainbow_stats.holds++;
                }
                sound_stop_in_interrupt();
                m->start_field++;
                g_rainbow_stats.held_fields++;
            }
            else
            {
                const Slot *s = slot_of(m, c);
                const uint32_t seq = m->seq + c;
                /* Latch a complete pair even if a miss stops playback
                   between its two fields and the drive seeks elsewhere. */
                const uint32_t at = ((uint32_t)field & ~1u) - 4u * m->chunks[c].first_picture;
                const uint16_t *pair = m->field_table + ((uint32_t)field & ~1u);

                if (g_sound_start || (g_buffering && m->rate >= 0))
                {
                    adpcm_run(1);
                    g_sound_on = 1;
                    g_sound_start = 0;
                }
                if (g_buffering)
                {
                    g_resumed_at = g_field_count;
                    g_buffering = 0;
                }
                m->shown_chunk = c;
                g_rainbow_stats.fields = (uint32_t)field;
                if (!s->lost)
                {
                    g_record_word[0] = s->record[at];
                    g_record_word[1] = s->record[at + 1u];
                    g_record_offset[0] = 2u * pair[0];
                    g_record_offset[1] = 2u * pair[1];
                    g_keep = before(s->place[at], s->place[at + 1u]) ? s->place[at] : s->place[at + 1u];
                    g_keep_end = s->end;
                    g_keep_on = 1;
                    g_have_record = 1;
                }
                g_sound_play = m->sound_base + picture * RB_SOUND_PER_PICTURE;
                if ((field & 3) == 0)
                {
                    if (g_field_count - g_last_picture_field > RB_FIELDS_PER_PICTURE)
                    {
                        g_rainbow_stats.pause_fields += g_field_count - g_last_picture_field - RB_FIELDS_PER_PICTURE;
                    }
                    g_last_picture_field = g_field_count;
                }
                g_shown_seq = (int32_t)seq;
                g_rainbow_stats.pictures_shown = picture + 1u;
            }
        }
    }

    if (g_plane_on && g_have_record)
    {
        /* One field's transfer: 14 blocks of 16 lines from raster 14, from
           the record's page (the disc layer keeps D12 when it routes SCSI). */
        const uint32_t record = g_record_word[parity];
        const unsigned page = record >> 31;

        if (page != g_rainbow_page)
        {
            g_rainbow_page = page;
            king_reg(KREG_PAGES, (king_in(KREG_PAGES) & 0x0FFFu) | (g_rainbow_page << 12));
        }
        king_reg32(KREG_RB_ADDRESS, record & 0x3FFFFu);
        king_reg(KREG_RB_START_RASTER, RB_TRANSFER_RASTER);
        king_reg(KREG_RB_BLOCKS, RB_TRANSFER_BLOCKS);
        king_reg(KREG_RASTER_IRQ, RB_RASTER_LINE);
        king_reg(KREG_RB_CONTROL, 3);            /* transfer + raster interrupt */
    }
    else
    {
        king_reg(KREG_RASTER_IRQ, RB_RASTER_LINE);
        king_reg(KREG_RB_CONTROL, 2);            /* raster interrupt only */
    }
    if (switched)
    {
        Game_Switch();
    }

    /* Read the pad after rearming RAINBOW, even inside a blocking CD read. */
    if (g_running && !g_ended && (int32_t)(g_field_count - g_movie[g_cur].start_field) >= 0)
    {
        if (g_buffering ? Game_Buffering() : Game_Field(g_field_count - g_movie[g_cur].start_field))
        {
            g_ended = 1;
            g_next = 0;
            sound_stop_in_interrupt();
        }
    }
    else
    {
        Game_Idle();
    }
    king_select(status & 0x7Fu);
}

/* ------------------------------------------------------------------ sound */

static int tetsu_raster(void)
{
    unsigned a;
    unsigned b;

    do
    {
        __asm__ volatile ("in.h 0x300[r0], %0" : "=r"(a));
        __asm__ volatile ("in.h 0x300[r0], %0" : "=r"(b));
    }
    while ((a ^ b) & 0x3FE0u);
    return (int)((a >> 5) & 0x1FFu);
}

/* A decoder reset is sampled at -HSYNC: wait two raster steps. */
static void wait_two_rasters(void)
{
    int previous = tetsu_raster();
    int edges = 0;
    unsigned n;

    for (n = 0; n < 4000u; n++)
    {
        const int raster = tetsu_raster();

        if (raster == previous)
        {
            continue;
        }
        previous = raster;
        if (++edges >= 2)
        {
            return;
        }
    }
}

/* Both voices at their ring's start, waiting for the enable. */
static void sound_ready(void)
{
    int psw = irq_disable();
    int channel;

    adpcm_run(0);
    adpcm_set_volume(0, 0, 0);
    adpcm_set_volume(1, 0, 0);
    adpcm_set_control((adpcm_rate)g_rate, 1, 1, 1, 1);
    irq_restore(psw);

    wait_two_rasters();

    psw = irq_disable();
    adpcm_set_control((adpcm_rate)g_rate, 1, 1, 0, 0);
    for (channel = 0; channel < 2; channel++)
    {
        const uint32_t ring = ring_word(channel);

        king_reg(KREG_ADPCM_MODE_0 + (unsigned)channel, 1);   /* a ring, no interrupts */
        king_reg(channel ? KREG_ADPCM_START_1 : KREG_ADPCM_START_0, ring >> 8);
        king_reg32(channel ? KREG_ADPCM_END_1 : KREG_ADPCM_END_0, ring + RB_RING_WORDS - 1u);
        king_reg(channel ? KREG_ADPCM_HALF_1 : KREG_ADPCM_HALF_0, (ring + RB_RING_WORDS / 2u) >> 6);
    }
    (void)king_in(KREG_ADPCM_STATUS);
    adpcm_set_volume(0, 63, 0);        /* voice 0: left */
    adpcm_set_volume(1, 0, 63);        /* voice 1: right */
    cdda_set_volume(0, 0);
    irq_restore(psw);
}

/* Stopped, out of ring mode, both decoders held in reset. */
static void sound_off(void)
{
    const int psw = irq_disable();
    int channel;

    adpcm_run(0);
    g_sound_on = 0;
    g_sound_start = 0;
    adpcm_set_volume(0, 0, 0);
    adpcm_set_volume(1, 0, 0);
    for (channel = 0; channel < 2; channel++)
    {
        king_reg(KREG_ADPCM_MODE_0 + (unsigned)channel, 0);
    }
    adpcm_set_control((adpcm_rate)g_rate, 1, 1, 1, 1);
    (void)king_in(KREG_ADPCM_STATUS);
    irq_restore(psw);
}

static uint32_t sound_offset(const Movie *m, uint32_t c)
{
    uint32_t offset = 0;
    for (uint32_t i = 0; i < c; i++) offset += m->chunks[i].sound_words;
    return offset;
}

/* KRAM to KRAM through RAM, `words` from cursor `from` to cursor `to`.
   Forward: `to` may overlap the source from below. */
static void kram_copy(uint32_t from, uint32_t to, uint32_t words)
{
    while (words)
    {
        const uint32_t count = words < RB_COPY_WORDS ? words : RB_COPY_WORDS;
        uint32_t i;
        int psw;

        psw = irq_disable();
        king_set_kram_read(from, 1);
        irq_restore(psw);
        king_kram_read_bytes((u8 *)g_copy_buffer, count * 2u);

        psw = irq_disable();
        king_set_kram_write(to, 1);
        king_kram_stream();
        irq_restore(psw);
        for (i = 0; i < count; i++)
        {
            king_kram_put(g_copy_buffer[i]);
        }
        from += count;
        to += count;
        words -= count;
    }
}

/* Chunk c of m: its sound, from the buffer to its place in each ring. A
   chunk may cross to the next half inside its sound, so the source goes
   by places, a half at most at a time. */
static void copy_sound(const Movie *m, uint32_t c)
{
    const Slot *s = slot_of(m, c);
    const uint32_t words = m->chunks[c].sound_words;
    const uint32_t place = m->sound_base + sound_offset(m, c);
    int channel;

    if (m->rate < 0 || words == 0)
    {
        return;
    }
    for (channel = 0; channel < 2 && s->lost; channel++)
    {
        uint32_t at = place % RB_RING_WORDS;

        for (uint32_t left = words; left; )
        {
            uint32_t count = RB_RING_WORDS - at < left ? RB_RING_WORDS - at : left;
            const int psw = irq_disable();

            king_set_kram_write(0x80000000u | (ring_word(channel) + at), 1);
            irq_restore(psw);
            king_kram_fill_n(RB_SILENCE, count);
            at = (at + count) % RB_RING_WORDS;
            left -= count;
        }
    }
    for (channel = 0; channel < 2 && !s->lost; channel++)
    {
        uint32_t source = s->start + (uint32_t)channel * words;
        uint32_t at = place % RB_RING_WORDS;
        uint32_t left = words;

        while (left)
        {
            uint32_t count = RB_RING_WORDS - at;

            if (count > left)
            {
                count = left;
            }
            if (count > half_end(source) - source)
            {
                count = half_end(source) - source;
            }
            kram_copy(kram_at(source), 0x80000000u | (ring_word(channel) + at), count);
            source += count;
            at = (at + count) % RB_RING_WORDS;
            left -= count;
        }
    }
    g_sound_end = place + words;

    if (g_running && m == &g_movie[g_cur] && !g_ended &&
        (int32_t)(g_field_count - m->start_field) > (int32_t)(m->chunks[c].first_picture * RB_FIELDS_PER_PICTURE))
    {
        g_rainbow_stats.late_sound_chunks++;
    }
}

/* The rings stopped on a picture that was not in: when they start again it
   is from their first word, so the sound from that picture on goes there,
   and every later position moves with it. Only the held picture's chunk
   can have sound after it (chunks are read in order). */
static void fix_sound(void)
{
    Movie *m;
    uint32_t from;
    uint32_t words;
    uint32_t shift;
    int channel;
    int psw;

    if (!g_sound_fix)
    {
        return;
    }
    m = &g_movie[g_cur];
    from = m->sound_base + g_stall_picture * RB_SOUND_PER_PICTURE;
    words = (int32_t)(g_sound_end - from) > 0 ? g_sound_end - from : 0u;
    if (words > RB_RING_WORDS / 3u)
    {
        words = RB_RING_WORDS / 3u;    /* more than one chunk's: cannot be */
    }
    shift = from % RB_RING_WORDS;
    for (channel = 0; channel < 2 && shift && words; channel++)
    {
        const uint32_t ring = 0x80000000u | ring_word(channel);
        const uint32_t first = RB_RING_WORDS - shift < words ? RB_RING_WORDS - shift : words;

        psw = irq_disable();
        king_set_kram_read(ring + shift, 1);
        irq_restore(psw);
        king_kram_read_bytes((u8 *)g_move_buffer, first * 2u);
        if (first < words)
        {
            psw = irq_disable();
            king_set_kram_read(ring, 1);
            irq_restore(psw);
            king_kram_read_bytes((u8 *)(g_move_buffer + first), (words - first) * 2u);
        }
        psw = irq_disable();
        king_set_kram_write(ring, 1);
        king_kram_stream();
        irq_restore(psw);
        for (uint32_t i = 0; i < words; i++)
        {
            king_kram_put(g_move_buffer[i]);
        }
    }

    psw = irq_disable();
    m->sound_base -= shift;
    if (g_next)
    {
        g_movie[g_cur ^ 1u].sound_base -= shift;
    }
    g_sound_end -= shift;
    g_sound_play -= shift;
    g_sound_fix = 0;
    irq_restore(psw);
}

/* -------------------------------------------------------------- reading */

/* Chunk c of m (in slot s) has its first `sectors` in KRAM and checked:
   put its sound in the rings, then let the field interrupt show what it
   can. */
static void chunk_in(Movie *m, uint32_t c, Slot *s, uint32_t sectors)
{
    if (!s->sound && m->live && sectors >= s->sound_sectors)
    {
        copy_sound(m, c);
        s->sound = 1;
    }
    s->ready = sectors;
    fix_sound();
}

/* The chunk read straight into KRAM now. */
static void on_progress(uint32_t sectors)
{
    if (g_read_slot)
    {
        chunk_in(g_read_movie, g_read_chunk, g_read_slot, sectors);
    }
}

/* The movie track holds every movie twice: the copy starts g_copy_sectors
   after the first (f2track.py). Reads go to one of them, g_copy_at sectors
   on, and stay there, so no read seeks for the other one while both read
   well. A read that the disc itself failed, or that the drive fought for
   long, moves them to the other: its place there is another part of the
   disc, read with one long seek. */
static uint32_t g_copy_sectors;
static uint32_t g_copy_at;

void Rainbow_SetCopy(uint32_t sectors)
{
    g_copy_sectors = sectors;
    g_copy_at = 0;
    Disc_SetPatience(sectors ? RB_PATIENCE_FIELDS : 0u);
}

/* A chunk is not waited for for ever: it is given up (shown as the last
   picture held, with silence, while the movie's clock goes on) once a read
   of it has failed on both copies, or once its picture has been held
   RB_LOSE_FIELDS. Call after each failed read of chunk c of m, before
   read_failed moves to the other copy. 1: give it up. */
static int32_t g_fail_seq = -1;
static unsigned g_fail_sides;

static int give_up(const Movie *m, uint32_t c)
{
    const int32_t seq = (int32_t)(m->seq + c);

    if (seq != g_fail_seq)
    {
        g_fail_seq = seq;
        g_fail_sides = 0;
    }
    g_fail_sides |= g_copy_at ? 2u : 1u;
    if ((g_copy_sectors && g_fail_sides == 3u) ||
        (g_buffering && g_running && m == &g_movie[g_cur] &&
         g_field_count - g_hold_field >= RB_LOSE_FIELDS))
    {
        g_fail_seq = -1;
        g_rainbow_stats.lost_chunks++;
        return 1;
    }
    return 0;
}

/* Chunk c of m (slot s) is given up: all of it counts as in. */
static void lose_chunk(Movie *m, uint32_t c, Slot *s)
{
    /* This is the newest KRAM allocation. Lost slots advance the clock
       without latching records, so retaining their space can pin the
       buffer behind the last good picture forever. A verified prefix
       may already be on screen: keep that pair until its replacement.
       Publish lost and check the latch together against the field IRQ. */
    const int psw = irq_disable();
    s->lost = 1;
    if (!g_keep_on || g_keep_end != s->end)
    {
        g_cursor = s->reserved_from;
    }
    irq_restore(psw);
    chunk_in(m, c, s, s->sectors);
}

#define ON_DISC(lba) ((lba) + g_copy_at)

static void other_copy(void)
{
    if (g_copy_sectors)
    {
        g_copy_at = g_copy_at ? 0u : g_copy_sectors;
        g_rainbow_stats.copy_switches++;
    }
}

/* After a failed read that started at field `started`. 1: it was the last try. */
static int read_failed(uint32_t started, int tries)
{
    const int media = Disc_MediaFault();
    if (tries == RB_READ_TRIES || media || g_field_count - started > RB_COPY_AFTER_FIELDS)
    {
        other_copy();
    }
    return tries == RB_READ_TRIES;
}

/* The drive is given a one-sector read when it has been idle this long:
   pcfxemu's console-fitted drive stops its motor after 1.5 s without a read
   and then reads 7x slower for ~6 s (vendor/pcfxemu scsicd.c). */
static void keep_drive_spinning(uint32_t lba)
{
    if (g_field_count - g_last_read_field < RB_KEEP_ALIVE_FIELDS)
    {
        return;
    }
    (void)Disc_ReadToKram(ON_DISC(lba), RB_SCRATCH_WORD, 1, 1);
    g_last_read_field = g_field_count;
}

/* The place `end` may be written to: nothing on screen is a buffer's
   length before it. */
static int room_to(uint32_t end)
{
    const int psw = irq_disable();
    const int room = !g_keep_on || !before(g_keep + RB_BUFFER_WORDS, end);

    irq_restore(psw);
    return room;
}

/* A still or chunk written to places start..end-1 may write over the
   still (also a buffer's length on, the cursor having wrapped). */
static void passing(uint32_t start, uint32_t end)
{
    const uint32_t p = g_still.place;
    const uint32_t q = g_still.end;

    if (g_still.resident &&
        ((before(start, q) && before(p, end)) ||
         (before(start, q + RB_BUFFER_WORDS) && before(p + RB_BUFFER_WORDS, end))))
    {
        g_still.resident = 0;
    }
}

/* Words into chunk c of m where each of its records and its sound start,
   sorted, then where it ends. */
static unsigned chunk_units(const Movie *m, uint32_t c, uint32_t *unit)
{
    const RainbowChunk *k = &m->chunks[c];
    const uint16_t *table = m->field_table + 4u * k->first_picture;
    unsigned n = 1;
    unsigned i;

    unit[0] = 0;
    for (i = 0; i < 4u * k->pictures; i++)
    {
        const uint32_t at = 2u * table[i];
        unsigned j = n;

        while (j && unit[j - 1u] > at) j--;
        if (j && unit[j - 1u] == at) continue;
        for (unsigned l = n; l > j; l--) unit[l] = unit[l - 1u];
        unit[j] = at;
        n++;
    }
    unit[n] = k->sectors * Disc_BlockWords();
    return n;
}

/* Lays chunk c of m out from the cursor into its slot: 1 = done, 0 = the
   buffer has no room for it yet. A layout already made (a read again) is
   kept. A chunk lies at consecutive places; one that would cross the end
   of a half does so only after whole sectors of its sound (its records
   all on the far side), or starts at the next half. */
static int lay_out(Movie *m, uint32_t c)
{
    Slot *s = slot_of(m, c);
    const RainbowChunk *k = &m->chunks[c];
    const uint16_t *table = m->field_table + 4u * k->first_picture;
    const uint32_t block = Disc_BlockWords();
    const uint32_t total = k->sectors * block;
    uint32_t unit[4u * RB_MAX_PICTURES + 2u];
    const unsigned units = chunk_units(m, c, unit);
    /* Whole sectors of sound before the first record (units[0] is the
       sound's start, units[1] the first record's). */
    const uint32_t sound = m->rate >= 0 && k->sound_words && units > 1u ? unit[1] / block : 0u;
    uint32_t start = g_cursor;
    uint32_t split = 0;
    unsigned i;

    if (s->seq == (int32_t)(m->seq + c))
    {
        return 1;
    }
    for (;;)
    {
        const uint32_t end = half_end(start);
        uint32_t fit;

        if (!before(end, start + total))
        {
            break;
        }
        fit = (end - start) / block;
        if (fit > sound)
        {
            fit = sound;
        }
        if (fit && !before(half_end(end), end - fit * block + total))
        {
            start = end - fit * block;      /* the sound's first sectors before it */
            split = fit;
            break;
        }
        start = end;
    }
    if (!room_to(start + total))
    {
        return 0;
    }

    s->seq = -1;
    __asm__ volatile ("" : : : "memory");
    s->sectors = k->sectors;
    s->ready = 0;
    s->lost = 0;
    s->reserved_from = g_cursor;
    s->start = start;
    s->end = start + total;
    s->parts = split ? 2u : 1u;
    for (i = 0; i < s->parts; i++)
    {
        const uint32_t from = i ? split : 0u;
        const uint32_t at = kram_at(start + from * block);

        s->part[i].from = from;
        s->part[i].word = at & 0x3FFFFu;
        s->part[i].page = at >> 31;
    }
    s->sound_sectors = m->rate < 0 ? 0u : (2u * k->sound_words + block - 1u) / block;
    s->sound = m->rate < 0 || k->sound_words == 0;
    for (i = 0; i < 4u * k->pictures; i++)
    {
        const uint32_t at = 2u * table[i];
        unsigned u = 0;
        uint32_t need;

        s->place[i] = start + at;
        s->record[i] = kram_at(s->place[i]);
        while (unit[u] != at) u++;
        need = (unit[u + 1u] + block - 1u) / block;
        if ((i & 3u) == 0 || need > s->need[i / 4u])
        {
            s->need[i / 4u] = (uint16_t)need;
        }
    }
    passing(start, s->end);
    g_cursor = s->end;
    __asm__ volatile ("" : : : "memory");
    s->seq = (int32_t)(m->seq + c);
    return 1;
}

/* May sequence `seq` have a slot? The one it takes over, RB_SLOTS before
   it, must be off the screen. */
static int slot_free(uint32_t seq)
{
    const int32_t shown = g_shown_seq;

    return shown < 0 || (int32_t)(seq - (uint32_t)shown) < (int32_t)RB_SLOTS;
}

/* Chunk c of m can go into the rings: its sound ends a margin short of
   the picture on screen's. */
static int sound_room(const Movie *m, uint32_t c)
{
    if (!m->live || m->rate < 0)
    {
        return 1;
    }
    return (int32_t)(m->sound_base + sound_offset(m, c) + m->chunks[c].sound_words - g_sound_play) <=
           (int32_t)(RB_RING_WORDS - RB_RING_MARGIN);
}

/* Chunk c of m may be read now: a slot, its place in the buffer and room
   in the rings. */
static int can_read(Movie *m, uint32_t c)
{
    if (slot_free(m->seq + c) && sound_room(m, c) && lay_out(m, c))
    {
        return 1;
    }
    /* A refill spanning several short chunks can need the space held
       by the displayed pair. Let the IRQ advance as soon as the due
       picture and its sound are ready so that space can be released. */
    if (g_buffering && m == &g_movie[g_cur])
    {
        g_resume = 1;
    }
    return 0;
}

static void chunk_done(Movie *m, uint32_t c);

/* Reads chunk c of m (laid out), from where a read before stopped. */
static int read_chunk(Movie *m, uint32_t c)
{
    Slot *s = slot_of(m, c);
    const uint32_t started = g_field_count;
    const uint32_t total = m->chunks[c].sectors;
    uint32_t took;
    int tries = 0;

    g_read_movie = m;
    g_read_chunk = c;
    g_read_slot = s;
    while (s->ready < total)
    {
        /* Whole, unless the game may stop the movie: then in pieces, and a
           stop ends the read at the next one (a miss starts its movie
           without waiting for a chunk nobody will see). */
        const uint32_t done = s->ready & ~7u;
        const uint32_t n = g_interruptible && total - done > RB_PIECE_SECTORS ?
                           RB_PIECE_SECTORS : total - done;

        if (done && g_running && (m == &g_movie[g_cur] ? g_ended : !g_next))
        {
            g_read_slot = 0;
            g_last_read_field = g_field_count;
            g_rainbow_stats.dropped_reads++;
            return 0;
        }
        const uint32_t attempt = g_field_count;
        if (!Disc_ReadLaidOut(ON_DISC(m->lba + m->chunks[c].sector + done), done, n, s->part, s->parts,
                              m->checks + 16u * c + done / 8u, on_progress))
        {
            const int lose = give_up(m, c);

            g_rainbow_stats.failed_reads++;
            g_last_read_field = g_field_count;
            if (lose)
            {
                g_read_slot = 0;
                lose_chunk(m, c, s);
                break;
            }
            if (read_failed(attempt, ++tries) && g_copy_sectors)
            {
                /* The other copy at once, the drive given a clean start. */
                Disc_Recover();
                tries = 0;
            }
            else if (tries == RB_READ_TRIES)
            {
                /* The caller reads it again from where it stopped; the
                   drive gets a clean start. */
                g_read_slot = 0;
                Disc_Recover();
                g_last_read_field = g_field_count;
                return 0;
            }
            continue;
        }
        g_last_read_field = g_field_count;
    }
    g_read_slot = 0;

    took = g_field_count - started;
    if (took > g_rainbow_stats.longest_read)
    {
        g_rainbow_stats.longest_read = took;
    }
    chunk_done(m, c);
    return 1;
}

/* Chunk c of m is all in KRAM. */
static void chunk_done(Movie *m, uint32_t c)
{
    g_rainbow_stats.chunks_read++;
    m->next_chunk = c + 1u;

    if (g_running)
    {
        const int32_t lead = (int32_t)(m->start_field + m->chunks[c].first_picture * RB_FIELDS_PER_PICTURE - g_field_count);

        if (m == &g_movie[g_cur] && !g_ended && lead < (int32_t)g_rainbow_stats.least_lead)
        {
            g_rainbow_stats.least_lead = lead < 0 ? 0u : (uint32_t)lead;
        }
    }
}

/* ------------------------------------------------------- the RAM read-ahead */

/* When the KRAM buffer is full the drive does not wait: it reads the chunks
   after it into RAM, through two eight-sector places in KRAM (Disc_ReadToRam),
   while it can. Those chunks go into the KRAM buffer by CPU writes, in
   order, as the pictures before them leave the screen; every group written
   is read back and checked against its sum. A drive that stalls while
   reading into RAM is waited for in the disc layer, and there the chunks
   already in RAM keep going into KRAM (Disc_SetIdle), so a stall costs the
   lead of both buffers before a picture holds. Once RAM holds chunks every
   chunk goes through it, so the order stays that of the disc; once it is
   empty, chunks go straight into KRAM again. */

static void try_arm(Movie *m);

static Cached *cached_first(void)
{
    return g_cached_count ? &g_cached[g_cached_first] : 0;
}

static Cached *cached_last(void)
{
    return g_cached_count ? &g_cached[(g_cached_first + g_cached_count - 1u) % RB_CACHED] : 0;
}

static void cache_drop(void)
{
    if (g_cache_bad && g_cache_drops < RB_RAM_DROPS)
    {
        g_cache_drops++;
    }
    g_cached_count = 0;
    g_ram_cursor = 0;
    g_cache_bad = 0;
}

/* Sectors held in RAM now. */
static uint32_t cached_sectors(void)
{
    uint32_t n = 0;

    for (unsigned i = 0; i < g_cached_count; i++)
    {
        n += g_cached[(g_cached_first + i) % RB_CACHED].ready;
    }
    return n;
}

/* RAM for chunk c of m after the last one there; 0 = no room yet. */
static Cached *cache_add(Movie *m, uint32_t c)
{
    const uint32_t words = m->chunks[c].sectors * Disc_BlockWords();
    const Cached *first = cached_first();
    uint32_t at = g_ram_cursor;
    Cached *e;

    if (g_cached_count == RB_CACHED)
    {
        return 0;
    }
    if (at % RB_RAM_WORDS + words > RB_RAM_WORDS)
    {
        at += RB_RAM_WORDS - at % RB_RAM_WORDS;    /* a chunk lies in one piece */
    }
    if (first && at + words - first->at > RB_RAM_WORDS)
    {
        return 0;
    }
    e = &g_cached[(g_cached_first + g_cached_count) % RB_CACHED];
    e->m = m;
    e->c = c;
    e->at = at;
    e->sectors = m->chunks[c].sectors;
    e->ready = 0;
    e->moved = 0;
    e->lost = 0;
    g_ram_cursor = at + words;
    g_cached_count++;
    return e;
}

/* Drops the last RAM chunks while they belong to m. */
static void cache_forget(const Movie *m)
{
    Cached *e;

    while ((e = cached_last()) != 0 && e->m == m)
    {
        g_cached_count--;
        g_ram_cursor = e->at;
    }
    if (!g_cached_count)
    {
        g_ram_cursor = 0;
    }
}

/* The next chunk to go into KRAM: the current movie's, then the queued
   one's. 0 = none. */
static int kram_target(Movie **m, uint32_t *c)
{
    Movie *cur = &g_movie[g_cur];
    Movie *next = &g_movie[g_cur ^ 1u];

    if (!g_ended && cur->next_chunk < cur->chunk_count)
    {
        *m = cur;
        *c = cur->next_chunk;
        return 1;
    }
    if (g_next && next->next_chunk < next->chunk_count)
    {
        *m = next;
        *c = next->next_chunk;
        return 1;
    }
    return 0;
}

/* The chunk that follows chunk c of m on the disc read: 0 = none known. */
static int chunk_after(Movie *m, uint32_t c, Movie **after, uint32_t *ac)
{
    if (c + 1u < m->chunk_count)
    {
        *after = m;
        *ac = c + 1u;
        return 1;
    }
    if (m == &g_movie[g_cur] && g_next)
    {
        *after = &g_movie[g_cur ^ 1u];
        *ac = 0;
        return 1;
    }
    return 0;
}

/* The chunk to read into RAM next: the last one there if it is not all in,
   else the one after it (or, with none there, the next for KRAM). *e is
   its RAM chunk if it has one. 0 = none. */
static int fetch_target(Movie **m, uint32_t *c, Cached **e)
{
    Cached *last = cached_last();

    *e = 0;
    if (!last)
    {
        return kram_target(m, c);
    }
    if (last->ready < last->sectors)
    {
        *e = last;
        *m = last->m;
        *c = last->c;
        return 1;
    }
    return chunk_after(last->m, last->c, m, c);
}

/* Group g (n sectors) of RAM chunk e into its places in slot s, then read
   back and checked against its sum. 1 = it is in. */
static int write_group(const Cached *e, const Slot *s, uint32_t g, uint32_t n)
{
    const uint32_t block = Disc_BlockWords();
    const uint32_t check = e->m->checks[16u * e->c + g];
    const uint16_t *src = g_ram + e->at % RB_RAM_WORDS + g * 8u * block;
    const uint32_t from = s->start + g * 8u * block;
    const uint32_t total = n * block;
    uint32_t sum = 0, weighted = 0;
    uint32_t done;
    int psw;

    /* By runs inside one 128K-word half, as the places are counted. */
    for (done = 0; done < total; )
    {
        const uint32_t place = from + done;
        uint32_t count = half_end(place) - place;

        if (count > total - done)
        {
            count = total - done;
        }
        psw = irq_disable();
        king_set_kram_write(kram_at(place), 1);
        irq_restore(psw);
        king_kram_write_n(src + done, count);
        done += count;
    }
    for (done = 0; done < total; )
    {
        const uint32_t place = from + done;
        uint32_t count = half_end(place) - place;

        if (count > total - done)
        {
            count = total - done;
        }
        psw = irq_disable();
        king_set_kram_read(kram_at(place), 1);
        __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"(14) : "memory");
        irq_restore(psw);
        for (uint32_t i = 0; i < count; i++)
        {
            unsigned value;

            __asm__ volatile ("in.h 0x604[r0], %0" : "=r"(value) : : "memory");
            sum += value;
            weighted += sum;
        }
        done += count;
    }
    return weighted == check;
}

/* Moves up to `groups` groups of the first RAM chunk into KRAM, as far as
   it is in RAM and the buffer, the slots and the rings have room for it.
   Returns the groups moved. */
static unsigned promote(unsigned groups)
{
    Cached *e = cached_first();
    unsigned moved = 0;
    Movie *m;
    uint32_t c;
    Slot *s;

    if (!e || g_cache_bad || !g_running || (g_ended && !g_next))
    {
        return 0;
    }
    m = e->m;
    c = e->c;
    if (!kram_target(&m, &c) || m != e->m || c != e->c)
    {
        g_cache_bad = 1;                   /* cannot be: start again from the disc */
        return 0;
    }
    if (!can_read(m, c))
    {
        return 0;
    }
    s = slot_of(m, c);
    if (e->moved < (s->ready & ~7u))
    {
        e->moved = s->ready & ~7u;         /* part read straight into KRAM before */
    }
    if (e->lost)
    {
        lose_chunk(m, c, s);
        e->moved = e->sectors;
    }
    while (moved < groups && e->moved < e->ready)
    {
        const uint32_t g = e->moved / 8u;
        const uint32_t n = e->sectors - e->moved < 8u ? e->sectors - e->moved : 8u;
        unsigned tries = 0;

        while (!write_group(e, s, g, n))
        {
            g_ram_rewrites++;
            if (++tries == RB_REWRITES)
            {
                g_cache_bad = 1;
                return moved;
            }
        }
        e->moved += n;
        moved++;
        chunk_in(m, c, s, e->moved);
    }
    if (e->moved >= e->sectors)
    {
        g_cached_first = (g_cached_first + 1u) % RB_CACHED;
        if (!--g_cached_count)
        {
            g_ram_cursor = 0;
        }
        g_ram_chunks++;
        chunk_done(m, c);
        if (m != &g_movie[g_cur])
        {
            try_arm(m);
        }
    }
    return moved;
}

/* The disc layer's wait: move a group while reading into RAM (once a
   field when there is no room for one, so the drive is still polled). */
static void disc_idle(void)
{
    static uint32_t no_room;

    if (g_fetching && g_field_count != no_room && !promote(1))
    {
        no_room = g_field_count;
    }
}

static void fetch_progress(uint32_t sectors)
{
    Cached *e = g_fetching;

    if (e)
    {
        e->ready = sectors;
    }
}

/* Reads the next chunk (or the next piece of it) into RAM if there is one
   and room for it, trying again as read_chunk does. 1 = read, -1 = it kept
   failing (the drive has had a clean start), 0 = nothing to read. */
static int fetch_ahead(void)
{
    Movie *m;
    uint32_t c;
    Cached *e;
    uint32_t held;
    int tries = 0;

    if (g_cache_bad || g_cache_drops >= RB_RAM_DROPS || !fetch_target(&m, &c, &e))
    {
        return 0;
    }
    if (!e && !(e = cache_add(m, c)))
    {
        return 0;
    }
    for (;;)
    {
        const uint32_t total = e->sectors;
        const uint32_t done = e->ready & ~7u;
        const uint32_t n = g_interruptible && total - done > RB_PIECE_SECTORS ? RB_PIECE_SECTORS : total - done;
        const uint32_t attempt = g_field_count;
        int ok, last;

        g_fetching = e;
        ok = Disc_ReadToRam(ON_DISC(m->lba + m->chunks[c].sector + done), done, n,
                            0x80000000u | RB_STAGE_WORD, g_ram + e->at % RB_RAM_WORDS,
                            m->checks + 16u * c + done / 8u, fetch_progress);
        g_fetching = 0;
        g_last_read_field = g_field_count;
        held = cached_sectors();
        if (held > g_ram_most)
        {
            g_ram_most = held;
        }
        if (ok)
        {
            return 1;
        }
        g_rainbow_stats.failed_reads++;
        if (give_up(m, c))
        {
            e->lost = 1;
            e->ready = e->sectors;
            return 1;
        }
        last = read_failed(attempt, ++tries);
        if (g_cache_bad || !g_running || (g_ended && !g_next))
        {
            return -1;                 /* nobody waits for it now */
        }
        if (last)
        {
            Disc_Recover();
            g_last_read_field = g_field_count;
            if (!g_copy_sectors)
            {
                return -1;
            }
            tries = 0;                 /* on, from the other copy */
        }
    }
}

/* ------------------------------------------------------------- movies */

static int is_movie_header(const uint8_t *sector)
{
    return sector[0] == 'R' && sector[1] == 'M' && sector[2] == 'V' && sector[3] == '2' &&
           read32(sector + 4) != 0 && read32(sector + 8) != 0;
}

static int parse(Movie *m, const void *header, uint32_t lba)
{
    const uint8_t *h = (const uint8_t *)header;
    uint32_t slot;
    uint32_t i;

    if (!is_movie_header(h))
    {
        return RAINBOW_ERR_FORMAT;
    }
    m->pictures = read32(h + 4);
    m->chunk_count = read32(h + 8);
    m->rate = read16(h + 14) == 0xFFFFu ? -1 : (int)read16(h + 14);
    slot = read32(h + 16);
    m->chunks = (const RainbowChunk *)(h + 24);
    m->field_table = (const uint16_t *)(h + 24 + 16u * m->chunk_count);
    m->checks = (const uint32_t *)(m->field_table + 4u * m->pictures);
    m->shown_chunk = 0;
    m->lba = lba;
    m->next_chunk = 0;
    m->sound_words = 0;
    m->live = 0;
    if (m->rate > 1 || m->chunk_count == 0 ||
        (m->rate >= 0 && (slot == 0 || 3u * slot > RB_RING_WORDS - RB_RING_MARGIN)))
    {
        return RAINBOW_ERR_FORMAT;
    }
    for (i = 0; i < m->chunk_count; i++)
    {
        if (m->chunks[i].sectors == 0 || m->chunks[i].pictures == 0 ||
            m->chunks[i].pictures > RB_MAX_PICTURES ||
            m->chunks[i].sectors * Disc_BlockWords() > RB_CHUNK_WORDS)
        {
            return RAINBOW_ERR_FORMAT;
        }
        m->sound_words += m->chunks[i].sound_words;
    }
    return RAINBOW_OK;
}

static uint32_t first_chunks(const Movie *m)
{
    return m->chunk_count < 2u ? m->chunk_count : 2u;
}

/* Starts m (its first chunks read) two fields from now, its sound from the
   rings' start. Called with the previous movie stopped or ended. */
static void start_cold(unsigned slot)
{
    Movie *m = &g_movie[slot];
    uint32_t c;
    int psw;

    m->sound_base = 0;
    g_sound_end = 0;
    g_sound_play = 0;
    g_sound_fix = 0;
    if (m->rate >= 0)
    {
        g_rate = m->rate;
        sound_ready();
        /* Every chunk whose sound is in, a part-read one included. */
        for (c = 0; c < m->chunk_count; c++)
        {
            Slot *s = slot_of(m, c);

            if (s->seq != (int32_t)(m->seq + c) || s->ready < s->sound_sectors)
            {
                break;
            }
            copy_sound(m, c);
            s->sound = 1;
        }
    }
    m->live = 1;

    psw = irq_disable();
    g_cur = slot;
    g_next = 0;
    g_ended = 0;
    g_buffering = 0;
    /* Two or three fields from now: an even field (see PICTURE). */
    m->start_field = g_field_count + 2u;
    m->start_field += (m->start_field ^ g_count_phase) & 1u;
    g_sound_start = m->rate >= 0;
    g_running = 1;
    g_switches++;
    g_rainbow_stats.state = 2;
    g_rainbow_stats.movies_played++;
    g_rainbow_stats.lba = m->lba;
    g_rainbow_stats.pictures = m->pictures;
    g_rainbow_stats.chunks = m->chunk_count;
    g_rainbow_stats.pictures_shown = 0;
    g_rainbow_stats.fields = 0;
    Game_Switch();
    irq_restore(psw);

    /* Picture 0's first field is decoded before a blank plane is shown (an
       idle RAINBOW shows stale output). A movie that starts on black fades
       in from it. */
    while ((int32_t)(g_field_count - m->start_field) < 1)
    {
    }
    psw = irq_disable();
    if (!g_plane_on)
    {
        g_fade = 1;
        g_fade_start = m->start_field;
        fade_level(g_field_count - m->start_field);
        show_plane(1);
    }
    irq_restore(psw);
}

/* Starts a fade out of the picture on screen (interrupts held off). A fade
   in on its way turns back from the level it reached. */
static void fade_out(void)
{
    if (g_plane_on && g_fade >= 0)
    {
        const uint32_t i = g_field_count - g_fade_start;
        const uint32_t back = g_fade > 0 && i < RB_FADE_FIELDS ? RB_FADE_FIELDS - 1u - i : 0u;

        g_fade_start = g_field_count + 1u - back;
        g_fade = -1;
    }
}

void Rainbow_FadeStill(void)
{
    const int psw = irq_disable();

    if (!g_running)
    {
        fade_out();
    }
    irq_restore(psw);
}

void Rainbow_Stop(int blank)
{
    int psw;

    if (!g_initialised)
    {
        return;
    }
    psw = irq_disable();
    g_running = 0;
    g_buffering = 0;
    g_next = 0;
    g_ended = 1;
    irq_restore(psw);
    sound_off();
    psw = irq_disable();
    g_sound_fix = 0;
    if (blank == RAINBOW_FADE)
    {
        /* The picture stays in the buffer (Rainbow_Play reads after it)
           while the field interrupt fades it out. */
        fade_out();
    }
    else if (blank)
    {
        g_fade = 0;
        cellophane(8, 8);
        show_plane(0);
        g_have_record = 0;
        g_keep_on = 0;
    }
    irq_restore(psw);
    g_rainbow_stats.state = 3;
}

void Rainbow_Palette(unsigned first, const uint16_t *colors, unsigned n)
{
    const int psw = irq_disable();   /* the fades select TETSU registers too */

    tetsu_set_palette_n((u16)first, colors, n);
    irq_restore(psw);
}

int Rainbow_Fading(void)
{
    return g_fade;
}

void Rainbow_Interruptible(int on)
{
    g_interruptible = on;
}

/* Nothing plays: what the buffer holds after the picture on screen (or all
   of it, with none) is free, and no slot is in use. */
static void forget_chunks(uint32_t seq)
{
    unsigned i;
    int psw;

    for (i = 0; i < RB_SLOTS; i++)
    {
        g_slot[i].seq = -1;
    }
    cache_drop();
    psw = irq_disable();
    if (g_keep_on)
    {
        g_cursor = g_keep_end;
    }
    g_shown_seq = (int32_t)seq - 1;
    irq_restore(psw);
}

static int play(const void *header, uint32_t lba, int blank, uint32_t not_before, volatile const unsigned *cancel)
{
    const unsigned cur = g_cur;
    const unsigned slot = cur ^ 1u;
    Movie *m = &g_movie[slot];
    uint32_t c;
    int result;

    if (!g_initialised)
    {
        return RAINBOW_ERR_STATE;
    }
    Rainbow_Stop(blank);
    g_still.wanted = 0;
    result = parse(m, header, lba);
    if (result != RAINBOW_OK)
    {
        return result;
    }

    m->seq = g_movie[cur].seq + g_movie[cur].chunk_count + RB_SLOTS;
    forget_chunks(m->seq);
    g_rainbow_stats.state = 1;
    for (c = 0; c < first_chunks(m); c++)
    {
        /* Two chunks and the picture on screen's always fit. */
        if (!lay_out(m, c) || !read_chunk(m, c))
        {
            return RAINBOW_ERR_READ;
        }
    }
    while (g_fade < 0)
    {
        /* the fade out ends on black before the movie comes in */
    }
    while ((int32_t)(g_field_count - not_before) < 0)
    {
        if (cancel && *cancel)
        {
            return RAINBOW_CANCELLED;
        }
    }
    if (cancel && *cancel)
    {
        return RAINBOW_CANCELLED;
    }
    start_cold(slot);
    return RAINBOW_OK;
}

int Rainbow_Play(const void *header, uint32_t lba, int blank)
{
    return play(header, lba, blank, g_field_count, 0);
}

int Rainbow_PlayAt(const void *header, uint32_t lba, uint32_t not_before, volatile const unsigned *cancel)
{
    return play(header, lba, 0, not_before, cancel);
}

/* The still into the buffer at the cursor, all in one half. 1 = in. */
static int read_still(void)
{
    const uint32_t block = Disc_BlockWords();
    const uint32_t words = g_still.sectors * block;
    uint32_t place = g_cursor;
    int tries;

    if (g_still.resident)
    {
        return 1;
    }
    if (before(half_end(place), place + words))
    {
        place = half_end(place);
    }
    if (!room_to(place + words))
    {
        return 0;
    }
    passing(place, place + words);
    g_cursor = place + words;
    for (tries = 0; tries < RB_READ_TRIES; tries++)
    {
        const uint32_t at = kram_at(place);
        const uint32_t attempt = g_field_count;

        if (Disc_ReadVerified(ON_DISC(g_still.lba), at & 0x3FFFFu, g_still.sectors, (int)(at >> 31), g_still.checks))
        {
            g_last_read_field = g_field_count;
            g_still.place = place;
            g_still.end = place + words;
            g_still.resident = 1;
            return 1;
        }
        g_rainbow_stats.failed_reads++;
        (void)read_failed(attempt, tries + 1);
    }
    Disc_Recover();
    g_last_read_field = g_field_count;
    return 0;
}

int Rainbow_LoadStill(uint32_t lba, uint32_t sectors, uint32_t even_at, uint32_t odd_at, const uint32_t *checks)
{
    if (!g_initialised || !sectors || sectors * Disc_BlockWords() > RB_CHUNK_WORDS)
    {
        return 0;
    }
    g_still.lba = lba;
    g_still.sectors = sectors;
    g_still.even_at = even_at;
    g_still.odd_at = odd_at;
    g_still.checks = checks;
    g_still.resident = 0;
    return read_still();
}

void Rainbow_WantStill(void)
{
    g_still.wanted = 1;
}

void Rainbow_ShowStill(void)
{
    int psw;
    int rounds;

    if (!g_still.sectors)
    {
        return;
    }
    Rainbow_Stop(0);
    while (g_fade < 0)
    {
        /* a fade out ends on black first */
    }
    g_still.wanted = 0;
    {
        const Movie *m = &g_movie[g_cur];
        forget_chunks(m->seq + m->chunk_count + RB_SLOTS);
    }
    for (rounds = 0; !read_still(); rounds++)
    {
        if (rounds == 2)
        {
            return;                         /* the screen stays as it is */
        }
    }
    psw = irq_disable();
    g_record_word[0] = kram_at(g_still.place + 2u * g_still.even_at);
    g_record_word[1] = kram_at(g_still.place + 2u * g_still.odd_at);
    g_record_offset[0] = 2u * g_still.even_at;
    g_record_offset[1] = 2u * g_still.odd_at;
    g_have_record = 1;
    g_keep = g_still.place;
    g_keep_end = g_still.end;
    g_keep_on = 1;
    if (!g_plane_on)
    {
        g_fade = 1;
        g_fade_start = g_field_count + 1u;
        fade_level(0);
        show_plane(1);
    }
    irq_restore(psw);
}

int Rainbow_Queue(const void *header, uint32_t lba)
{
    const unsigned slot = g_cur ^ 1u;
    const Movie *cur = &g_movie[g_cur];
    Movie *m = &g_movie[slot];
    int result;

    if (!g_running || g_next)
    {
        return RAINBOW_ERR_STATE;
    }
    result = parse(m, header, lba);
    if (result != RAINBOW_OK)
    {
        return result;
    }
    cache_forget(m);                    /* a queued movie the game let go */
    m->seq = cur->seq + cur->chunk_count;
    m->sound_base = cur->sound_base + cur->sound_words;
    m->live = 1;
    g_seeked = 0;
    g_next = 1;
    return RAINBOW_OK;
}

/* The queued movie's first chunk is in: it follows the current movie's last
   picture if that is at least two fields away. */
static void try_arm(Movie *m)
{
    const int psw = irq_disable();
    const Movie *cur = &g_movie[g_cur];
    const uint32_t end = cur->start_field + cur->pictures * RB_FIELDS_PER_PICTURE;

    if (g_next == 1 && !g_ended && !g_buffering && m->rate == cur->rate && m->rate == g_rate &&
        (int32_t)(end - g_field_count) >= 2)
    {
        m->start_field = end;
        g_next = 2;
    }
    irq_restore(psw);
}

/* The drive has nothing to read now: keep it spinning just before where
   it reads next (the movie header before a chunk 0, which primes a queued
   movie far away on the disc, so it costs its seek now). */
static void wait_at(Movie *m, uint32_t c)
{
    const uint32_t at = m->lba + m->chunks[c].sector;

    if (!c && m != &g_movie[g_cur] && !g_seeked)
    {
        (void)Disc_ReadToKram(ON_DISC(at - 1u), RB_SCRATCH_WORD, 1, 1);
        g_last_read_field = g_field_count;
        g_seeked = 1;
    }
    keep_drive_spinning(at - 1u);
}

int Rainbow_Service(void)
{
    const unsigned slot = g_cur ^ 1u;
    Movie *cur = &g_movie[slot ^ 1u];
    Movie *next = &g_movie[slot];
    Movie *m;
    uint32_t c;
    int result = 1;

    fix_sound();
    if (g_cache_bad)
    {
        cache_drop();                  /* the disc again, straight into KRAM */
    }
    if (!g_running || (g_ended && !g_next))
    {
        return 0;
    }

    if (g_next == 1 && g_ended && next->next_chunk >= first_chunks(next))
    {
        /* Too late to follow on: hold the picture, restart the sound. */
        g_rainbow_stats.state = 1;
        start_cold(g_cur ^ 1u);
        return 1;
    }

    if (kram_target(&m, &c))
    {
        if (g_cached_count)
        {
            /* It is in RAM (or on its way there): read further ahead
               meanwhile, the disc layer moving it into KRAM as room comes;
               with nothing to read, just move it. */
            const int fetched = fetch_ahead();
            Movie *fm;
            uint32_t fc;
            Cached *fe;

            (void)promote(~0u);
            if (fetched < 0)
            {
                result = g_buffering ? RAINBOW_ERR_READ : 1;
            }
            else if (!fetched)
            {
                if (fetch_target(&fm, &fc, &fe)) wait_at(fm, fc);
                else keep_drive_spinning(cur->lba);
            }
        }
        else if (can_read(m, c))
        {
            if (!read_chunk(m, c))
            {
                if (m != cur)
                {
                    /* A queued movie can take over during its second read.
                       Never discard that movie or its successor on a late
                       retry. */
                    const int psw = irq_disable();
                    if (g_cur != slot && g_next == 1) g_next = 0;
                    irq_restore(psw);
                }
                if (g_ended && !g_next) return 0;
                return g_buffering ? RAINBOW_ERR_READ : 1;
            }
            if (m != cur && !g_next && g_cur != slot) return !g_ended;  /* dropped by the game */
        }
        else
        {
            /* No room in KRAM for it yet: into RAM. */
            const int fetched = fetch_ahead();

            if (fetched < 0)
            {
                result = g_buffering ? RAINBOW_ERR_READ : 1;
            }
            else if (!fetched)
            {
                wait_at(m, c);
            }
        }
        if (g_ended && !g_next)
        {
            return 0;
        }
        if (g_next == 1 && g_cur != slot && next->next_chunk)
        {
            try_arm(next);
        }
        return result;
    }

    if (!g_next)
    {
        /* Nothing follows: the still now, if it is to come next. */
        if (g_still.wanted && !g_still.resident && !g_ended)
        {
            (void)read_still();
            return 1;
        }
        keep_drive_spinning(cur->lba);
        return 1;
    }
    if (g_next == 1)
    {
        try_arm(next);
        keep_drive_spinning(cur->lba);
        return 1;
    }
    /* The queued movie will take over with all of it in. */
    const RainbowChunk *last = &next->chunks[next->chunk_count - 1u];
    keep_drive_spinning(next->lba + last->sector + last->sectors - 1u);
    return 1;
}

int Rainbow_IsPlaying(void)
{
    return g_running && !g_ended;
}

uint32_t Rainbow_Switches(void)
{
    return g_switches;
}

uint32_t Rainbow_FieldCount(void)
{
    return g_field_count;
}

void Rainbow_WaitFields(uint32_t count)
{
    wait_fields(count);
}

uint32_t Rainbow_Locate(uint32_t lba, uint32_t bytes)
{
    DiscFoundBy found_by;
    uint32_t found;

    if ((bytes != 2048u && bytes != RB_FORM2_BYTES) ||
        (Disc_BlockWords() != bytes / 2u && !Disc_SetBlock(bytes)))
    {
        return 0;
    }
    found = Disc_Locate(lba, is_movie_header, g_sector, RB_SCRATCH_WORD, 1, &found_by);
    if (!found)
    {
        Disc_Recover();   /* the caller asks again */
    }

    g_rainbow_stats.found_by = (uint32_t)found_by;
    g_rainbow_stats.data_tracks = (uint32_t)Disc_DataTracks(0);
    g_last_read_field = g_field_count;
    return found;
}

/* ----------------------------------------------------------- set-up */

/* KRAM mode, all of KRAM cleared, no BG fetching (so CPU writes run at full
   speed), SCSI and RAINBOW on page 0 to start with, ADPCM on page 1. */
static void king_setup(void)
{
    int page;
    int bank;

    king_disable_microprogram();
    king_set_bg_mode(KING_BGMODE_NONE, KING_BGMODE_NONE, KING_BGMODE_NONE, KING_BGMODE_NONE);
    king_set_bg_prio(KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, 0);
    king_set_kram_mode(1);
    for (page = 1; page >= 0; page--)
    {
        for (bank = 1; bank >= 0; bank--)
        {
            king_set_kram_write(((uint32_t)page << 31) | ((uint32_t)bank << 17), 1);
            king_kram_fill_n(0, 0x20000u);
        }
    }
    king_set_kram_pages(0, 0, 0, 1);
    g_rainbow_page = 0;
}

/* The RAINBOW decoder: no scroll, not endless (a movie does not pan:
   pcfx-rainbow section 3), enabled. */
static void rainbow_setup(void)
{
    port_b(0x200, 0);
    port_b(0x202, 0);
    port_h(0x208, 0xFF80);
    port_h(0x20C, 0);
    port_h(0x210, 0);
    port_h(0x214, 0);
    port_h(0x204, 1);
}

void Rainbow_Init(uint32_t linked_track_lba)
{
    unsigned status;
    unsigned i;

    irq_disable();
    king_setup();
    tetsu_init();
    tetsu_set_palette(0, 0x0088);              /* black behind the movie */
    tetsu_set_priorities(7, 6, 5, 4, 3, 2, 1); /* unique priorities; RAINBOW 1 */
    show_plane(0);
    rainbow_setup();
    for (i = 0; i < RB_SLOTS; i++)
    {
        g_slot[i].seq = -1;
    }
    g_shown_seq = -1;
    g_ended = 1;
    g_rainbow_stats.least_lead = 0xFFFFu;

    Disc_Init(linked_track_lba);
    Disc_SetIdle(disc_idle);

    /* Clear what may be pending, then take the KING interrupt (level 13). */
    king_reg(KREG_RB_CONTROL, 0);
    (void)king_in(0x07);
    (void)king_in(0x0B);
    (void)king_in(KREG_ADPCM_STATUS);
    status = king_status();
    (void)status;
    irq_set_handler(0xD, field_interrupt);
    irq_set_mask(0xFB);                        /* level 13 only */
    irq_set_level(8);
    king_reg(KREG_RASTER_IRQ, RB_RASTER_LINE);
    king_reg(KREG_RB_CONTROL, 2);
    g_initialised = 1;
    irq_enable();
}
