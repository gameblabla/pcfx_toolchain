/*
 * rainbow_player.c - PC-FX RAINBOW movie player (see rainbow_player.h).
 *
 * Ported from the XenoSaga PC-FX port's `movie` program
 * (backend/pcfx/prog/movie.c, 2026-12-10), the 8-sectors-a-picture build that
 * played a 748-picture movie in pcfx-headless with 0 held pictures, 0 late
 * sound chunks and 0 failed reads. Hardware facts: PCFX_Skills/pcfx-rainbow,
 * pcfx-kram-layout, pcfx-audio; DOCUMENTATION C6272 (KING), C6261 (TETSU).
 *
 * STREAMING
 * A movie (tools/rainbow/rainbow_movie.py) is a header (chunk table and
 * field table, read into RAM) and chunks of at most 128 sectors. Each chunk
 * is ONE disc read: one READ(10) and one count-0 KING SCSI DMA into one of
 * three 128K-word KRAM banks, chunk c in bank c % 3:
 *
 *     bank 0: page 0, words 0x00000..0x1FFFF
 *     bank 1: page 0, words 0x20000..0x3FFFF
 *     bank 2: page 1, words 0x00000..0x1FFFF
 *
 * The field interrupt points the RAINBOW at the page of the record it arms
 * (KING register 0x0F, D12), so the drive can run two chunks ahead: chunk
 * k + 3 is read as soon as the display has left chunk k. One read is ~126
 * sectors: ~0.9 s of the 2x drive with the ~65 ms every READ costs, against
 * ~0.93 s of pictures at 8 sectors a picture; the third bank absorbs a slow
 * read. pcfx-headless measures 46..54 fields for a 120-sector chunk.
 *
 * PICTURE
 * TETSU 256 dots, interlaced, only the RAINBOW plane shown. The KING raster
 * interrupt at line 2 (before the RAINBOW's transfer starts at raster 6)
 * re-arms one 15-block transfer per field, of the record of the picture due,
 * for the field's parity: a picture is two RAINBOW frames, its even rows and
 * its odd rows. A picture lasts 4 fields (14.985 a second). A picture whose
 * chunk has not arrived keeps the last one up (a hold, counted) and the
 * display catches up when it comes: the sound sets the pace.
 *
 * SOUND
 * ADPCM voice 0 left, voice 1 right, rate code 0 (31468.5 Hz = 525 samples a
 * field: the field clock's own crystal, so picture and sound cannot drift),
 * each voice a ring of 32K words (4.2 s) in KRAM page 1 (left 0x20000, right
 * 0x28000). The CPU copies a chunk's sound from its bank into the rings at its
 * own place in the movie's sound, once the chunk is read (~20 ms a chunk); at
 * most three chunks of sound are ahead of the voices. Both voices start in
 * the field interrupt that shows picture 0.
 */
#include <stdint.h>
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/v810.h>
#include <pcfx/sound.h>
#include <pcfx/contrlr.h>
#include <eris/scsi.h>
#include <eris/cd.h>

#include "rainbow_player.h"
#include "rainbow_disc.h"

/* ------------------------------------------------------------- constants */

#define RB_MAGIC_0              'R'
#define RB_MAGIC_1              'M'
#define RB_MAGIC_2              'V'
#define RB_MAGIC_3              '1'

#define RB_RASTER_LINE          2u        /* the field interrupt's raster */
#define RB_TRANSFER_RASTER      6u        /* RAINBOW transfer start (16 rasters before display) */
#define RB_TRANSFER_BLOCKS      15u       /* 15 strips of 16 lines = 240 */
#define RB_FIELDS_PER_PICTURE   4u

#define RB_BANKS                3u
#define RB_BANK_SECTORS         128u      /* 128K words */
#define RB_RING_WORDS           0x8000u   /* each ADPCM voice's ring, page 1 */
#define RB_RING_MARGIN          1024u
#define RB_KEEP_ALIVE_WORD      0x30000u  /* page 1: the keep-alive read's sector */
#define RB_KEEP_ALIVE_FIELDS    60u
#define RB_READ_TRIES           3
#define RB_HEADER_MAX_SECTORS   32u       /* 64 KB: ~13 minutes of movie */
#define RB_COPY_WORDS           512u

/* KING interrupt status bits (port 0x600 read) */
#define KING_IRQ_ADPCM          0x0400u
#define KING_IRQ_RASTER         0x0800u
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

/* ------------------------------------------------------------ the header */

typedef struct
{
    uint32_t sector;          /* first sector, from the movie's start */
    uint16_t sectors;
    uint16_t pictures;
    uint32_t first_picture;
    uint32_t sound_words;     /* per channel */
} RainbowChunk;

static uint8_t g_header[RB_HEADER_MAX_SECTORS * 2048u] __attribute__((aligned(4)));
static const RainbowChunk *g_chunks;
static const uint16_t *g_field_table;     /* per picture: even, odd record offset (32-bit units) */
static uint32_t g_picture_count;
static uint32_t g_chunk_count;
static uint32_t g_pictures_per_chunk;
static uint32_t g_movie_lba;
static int g_rate;                        /* ADPCM rate code; -1 = no sound */

/* -------------------------------------------- state shared with the interrupt */

volatile RainbowStats g_rainbow_stats;

static volatile uint32_t g_field_count;   /* every field since Rainbow_Init */
static volatile uint32_t g_start_field;   /* the field that shows picture 0 */
static volatile int g_running;
static volatile int g_finished;
static volatile int g_sound_on;
static volatile int32_t g_bank_chunk[RB_BANKS];   /* the chunk in each bank, -1 none */
static volatile uint32_t g_record_word[2];        /* the record each parity shows */
static volatile unsigned g_record_page[2];        /* and its KRAM page */
static volatile int g_have_record[2];
static unsigned g_rainbow_page;                   /* the RAINBOW's page now (register 0x0F D12) */

/* main-loop state */
static uint32_t g_next_chunk;
static uint32_t g_sound_written;          /* sound words written to the rings so far */
static uint32_t g_last_read_field;
static uint16_t g_pad_held;
static int g_initialised;
static uint16_t g_copy_buffer[RB_COPY_WORDS];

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

static uint32_t bank_word(uint32_t bank)
{
    return bank == 1u ? 0x20000u : 0u;
}

static int bank_page(uint32_t bank)
{
    return bank == 2u ? 1 : 0;
}

static uint32_t ring_word(int channel)
{
    return channel ? 0x28000u : 0x20000u;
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
                         TETSU_COLORS_16, TETSU_COLORS_16, 0, 0, 0, 0, 0, 0, on);
}

static void wait_fields(uint32_t count)
{
    const uint32_t start = g_field_count;

    while (g_field_count - start < count)
    {
    }
}

/* Fields since picture 0 (negative before it). */
static int32_t movie_field(void)
{
    return (int32_t)(g_field_count - g_start_field);
}

/* ------------------------------------------------------ the field interrupt */

static void field_interrupt(void)
{
    /* The interrupted code's register select; the read also acknowledges the
       raster interrupt. It is put back before returning. */
    const unsigned status = king_status();
    unsigned parity;

    if (status & KING_IRQ_ADPCM)
    {
        (void)king_in(KREG_ADPCM_STATUS);     /* rings raise none; a stray one is cleared */
    }
    if (status & KING_IRQ_DMA_END)
    {
        (void)king_in(0x0B);                  /* a disc transfer's end would hold the line */
    }
    if (status & KING_IRQ_SCSI)
    {
        (void)king_in(0x07);                  /* the SCSI interrupt: read 7 resets it, else it storms */
    }
    if (!(status & KING_IRQ_RASTER))
    {
        king_select(status & 0x7Fu);
        return;
    }

    g_field_count++;
    parity = (unsigned)tetsu_get_field() & 1u;   /* 0 = even rows, 1 = odd rows */

    if (g_running && !g_finished)
    {
        const int32_t field = movie_field();

        if (field >= 0)
        {
            const uint32_t picture = (uint32_t)field / RB_FIELDS_PER_PICTURE;

            if (field == 0 && g_rate >= 0)
            {
                adpcm_run(1);
                g_sound_on = 1;
            }

            if (picture >= g_picture_count)
            {
                g_finished = 1;
                if (g_sound_on)
                {
                    adpcm_run(0);
                    g_sound_on = 0;
                }
            }
            else
            {
                const uint32_t chunk = picture / g_pictures_per_chunk;
                const uint32_t bank = chunk % RB_BANKS;

                if (g_bank_chunk[bank] == (int32_t)chunk)
                {
                    g_record_word[parity] = bank_word(bank) + 2u * g_field_table[2u * picture + parity];
                    g_record_page[parity] = (unsigned)bank_page(bank);
                    g_have_record[parity] = 1;
                    g_rainbow_stats.pictures_shown = picture + 1u;
                }
                else
                {
                    g_rainbow_stats.held_fields++;
                }
            }
            g_rainbow_stats.fields = (uint32_t)field;
        }
    }

    king_reg(KREG_RB_CONTROL, 0);
    if (g_running && g_have_record[parity])
    {
        /* One field's transfer: 15 blocks of 16 lines from raster 6, from
           the record's page (the disc layer keeps D12 when it routes SCSI). */
        if (g_record_page[parity] != g_rainbow_page)
        {
            g_rainbow_page = g_record_page[parity];
            king_reg(KREG_PAGES, (king_in(KREG_PAGES) & 0x0FFFu) | (g_rainbow_page << 12));
        }
        king_reg32(KREG_RB_ADDRESS, g_record_word[parity]);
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
    adpcm_set_volume(0, 0, 0);
    adpcm_set_volume(1, 0, 0);
    for (channel = 0; channel < 2; channel++)
    {
        king_reg(KREG_ADPCM_MODE_0 + (unsigned)channel, 0);
    }
    adpcm_set_control((adpcm_rate)(g_rate < 0 ? 0 : g_rate), 1, 1, 1, 1);
    (void)king_in(KREG_ADPCM_STATUS);
    irq_restore(psw);
}

/* Chunk c's sound: from its bank to its place in each ring (page 1). */
static void copy_sound(uint32_t c)
{
    const uint32_t words = g_chunks[c].sound_words;
    const uint32_t bank = c % RB_BANKS;
    const uint32_t source_page = bank_page(bank) ? 0x80000000u : 0u;
    int channel;

    if (g_rate < 0 || words == 0)
    {
        return;
    }

    for (channel = 0; channel < 2; channel++)
    {
        uint32_t source = bank_word(bank) + (uint32_t)channel * words;
        uint32_t at = g_sound_written % RB_RING_WORDS;
        uint32_t left = words;

        while (left)
        {
            const uint32_t room = RB_RING_WORDS - at;
            uint32_t count = left < RB_COPY_WORDS ? left : RB_COPY_WORDS;
            uint32_t i;
            int psw;

            if (count > room)
            {
                count = room;
            }

            psw = irq_disable();
            king_set_kram_read(source_page | source, 1);
            irq_restore(psw);
            king_kram_read_bytes((u8 *)g_copy_buffer, count * 2u);

            psw = irq_disable();
            king_set_kram_write(0x80000000u | (ring_word(channel) + at), 1);
            king_kram_stream();
            irq_restore(psw);
            for (i = 0; i < count; i++)
            {
                king_kram_put(g_copy_buffer[i]);
            }

            source += count;
            at = (at + count) % RB_RING_WORDS;
            left -= count;
        }
    }

    g_sound_written += words;
    if (g_running && movie_field() > (int32_t)(g_chunks[c].first_picture * RB_FIELDS_PER_PICTURE))
    {
        g_rainbow_stats.late_sound_chunks++;
    }
}

/* -------------------------------------------------------------- reading */

/* The drive is given a one-sector read when it has been idle this long:
   pcfxemu's console-fitted drive stops its motor after 1.5 s without a read
   and then reads 7x slower for ~6 s (vendor/pcfxemu scsicd.c). */
static void keep_drive_spinning(void)
{
    if (g_field_count - g_last_read_field < RB_KEEP_ALIVE_FIELDS)
    {
        return;
    }
    (void)Disc_ReadToKram(g_movie_lba, RB_KEEP_ALIVE_WORD, 1, 1);
    g_last_read_field = g_field_count;
}

static int read_chunk(uint32_t c)
{
    const uint32_t bank = c % RB_BANKS;
    const uint32_t started = g_field_count;
    uint32_t took;
    int tries;

    g_bank_chunk[bank] = -1;
    for (tries = 0; tries < RB_READ_TRIES; tries++)
    {
        if (Disc_ReadToKram(g_movie_lba + g_chunks[c].sector, bank_word(bank),
                            g_chunks[c].sectors, bank_page(bank)))
        {
            break;
        }
        g_rainbow_stats.failed_reads++;
    }
    g_last_read_field = g_field_count;
    if (tries == RB_READ_TRIES)
    {
        return 0;
    }

    took = g_field_count - started;
    if (took > g_rainbow_stats.longest_read)
    {
        g_rainbow_stats.longest_read = took;
    }

    copy_sound(c);
    g_bank_chunk[bank] = (int32_t)c;
    g_rainbow_stats.chunks_read = c + 1u;

    if (g_running)
    {
        const int32_t lead = (int32_t)(g_chunks[c].first_picture * RB_FIELDS_PER_PICTURE) - movie_field();

        if (lead < (int32_t)g_rainbow_stats.least_lead)
        {
            g_rainbow_stats.least_lead = lead < 0 ? 0u : (uint32_t)lead;
        }
    }
    return 1;
}

/* ------------------------------------------------------------- opening */

static int is_movie_header(const uint8_t *sector)
{
    return sector[0] == RB_MAGIC_0 && sector[1] == RB_MAGIC_1 &&
           sector[2] == RB_MAGIC_2 && sector[3] == RB_MAGIC_3 &&
           read32(sector + 4) != 0 && read32(sector + 8) != 0;
}

int Rainbow_Open(uint32_t lba)
{
    DiscFoundBy found_by;
    uint32_t header_sectors;
    uint32_t sound_slot;
    uint32_t i;

    if (!g_initialised || g_running)
    {
        return RAINBOW_ERR_STATE;
    }

    g_rainbow_stats.state = 0;
    g_rainbow_stats.pictures_shown = 0;
    g_rainbow_stats.fields = 0;
    g_rainbow_stats.held_fields = 0;
    g_rainbow_stats.late_sound_chunks = 0;
    g_rainbow_stats.failed_reads = 0;
    g_rainbow_stats.longest_read = 0;
    g_rainbow_stats.least_lead = 0xFFFFu;
    g_rainbow_stats.chunks_read = 0;

    /* The TOC first, the linked LBA as the fallback; bank 2 is the scratch. */
    g_movie_lba = Disc_Locate(lba, is_movie_header, g_header, bank_word(2), bank_page(2), &found_by);
    g_rainbow_stats.lba = g_movie_lba;
    g_rainbow_stats.found_by = (uint32_t)found_by;
    g_rainbow_stats.data_tracks = (uint32_t)Disc_DataTracks(0);
    if (g_movie_lba == 0)
    {
        return RAINBOW_ERR_NOT_FOUND;
    }

    header_sectors = read16(g_header + 12);
    if (header_sectors == 0 || header_sectors > RB_HEADER_MAX_SECTORS)
    {
        return RAINBOW_ERR_FORMAT;
    }
    if (header_sectors > 1)
    {
        if (!Disc_ReadToKram(g_movie_lba, bank_word(2), header_sectors, bank_page(2)))
        {
            return RAINBOW_ERR_READ;
        }
        Disc_KramToRam(g_header, bank_word(2), bank_page(2), header_sectors * 2048u);
    }

    g_picture_count = read32(g_header + 4);
    g_chunk_count = read32(g_header + 8);
    g_rate = read16(g_header + 14) == 0xFFFFu ? -1 : (int)read16(g_header + 14);
    sound_slot = read32(g_header + 16);
    g_chunks = (const RainbowChunk *)(g_header + 24);
    g_field_table = (const uint16_t *)(g_header + 24 + 16u * g_chunk_count);

    if (24u + 16u * g_chunk_count + 4u * g_picture_count > header_sectors * 2048u)
    {
        return RAINBOW_ERR_FORMAT;
    }
    if (g_rate > 1 || (g_rate >= 0 && (sound_slot == 0 || RB_BANKS * sound_slot > RB_RING_WORDS - RB_RING_MARGIN)))
    {
        return RAINBOW_ERR_FORMAT;
    }
    g_pictures_per_chunk = g_chunks[0].pictures;
    if (g_pictures_per_chunk == 0)
    {
        return RAINBOW_ERR_FORMAT;
    }
    for (i = 0; i < g_chunk_count; i++)
    {
        if (g_chunks[i].sectors == 0 || g_chunks[i].sectors > RB_BANK_SECTORS)
        {
            return RAINBOW_ERR_FORMAT;
        }
    }

    g_rainbow_stats.pictures = g_picture_count;
    g_rainbow_stats.chunks = g_chunk_count;
    g_rainbow_stats.state = 1;
    return RAINBOW_OK;
}

int Rainbow_Start(void)
{
    if (g_rainbow_stats.state != 1)
    {
        return RAINBOW_ERR_STATE;
    }

    g_running = 0;
    g_finished = 0;
    g_have_record[0] = 0;
    g_have_record[1] = 0;
    g_bank_chunk[0] = -1;
    g_bank_chunk[1] = -1;
    g_bank_chunk[2] = -1;
    g_sound_written = 0;

    if (!read_chunk(0) || (g_chunk_count > 1 && !read_chunk(1)))
    {
        return RAINBOW_ERR_READ;
    }
    g_next_chunk = 2;

    if (g_rate >= 0)
    {
        sound_ready();
    }

    /* Picture 0 two fields from now: its first field is decoded before the
       plane is shown (an idle RAINBOW shows stale output). */
    g_start_field = g_field_count + 2u;
    g_running = 1;
    g_rainbow_stats.state = 2;
    while (movie_field() < 1)
    {
    }
    show_plane(1);
    return RAINBOW_OK;
}

int Rainbow_Service(void)
{
    if (!g_running || g_finished)
    {
        return 0;
    }

    /* Chunk n goes to the bank of chunk n - 3, which is free once the display
       has reached chunk n - 2. */
    if (g_next_chunk < g_chunk_count &&
        (g_next_chunk < RB_BANKS ||
         movie_field() > (int32_t)(g_chunks[g_next_chunk - 2u].first_picture * RB_FIELDS_PER_PICTURE)))
    {
        if (!read_chunk(g_next_chunk))
        {
            return 0;
        }
        g_next_chunk++;
    }
    else
    {
        keep_drive_spinning();
    }
    return !g_finished;
}

int Rainbow_IsPlaying(void)
{
    return g_running && !g_finished;
}

uint32_t Rainbow_FieldCount(void)
{
    return g_field_count;
}

void Rainbow_WaitFields(uint32_t count)
{
    wait_fields(count);
}

void Rainbow_Stop(void)
{
    if (!g_initialised)
    {
        return;
    }
    if (g_rate >= 0 || g_sound_on)
    {
        sound_off();
    }
    show_plane(0);
    g_running = 0;
    wait_fields(2);                    /* the decoder idle before its banks are reused */
    if (g_rainbow_stats.state >= 2)
    {
        g_rainbow_stats.movies_played++;
    }
    g_rainbow_stats.state = 3;
}

/* ------------------------------------------------------------- high level */

static int run_pressed(void)
{
    const uint16_t pad = (uint16_t)contrlr_pad_read(0);
    const uint16_t edges = (uint16_t)(pad & ~g_pad_held);

    g_pad_held = pad;
    return (edges & JOY_RUN) != 0;
}

int Play_Video_Options(uint32_t lba, unsigned flags)
{
    int result = Rainbow_Open(lba);

    if (result != RAINBOW_OK)
    {
        return result;
    }
    result = Rainbow_Start();
    if (result == RAINBOW_OK)
    {
        g_pad_held = (uint16_t)contrlr_pad_read(0);   /* a button already held is not a skip */
        for (;;)
        {
            if ((flags & RAINBOW_PLAY_SKIPPABLE) && run_pressed())
            {
                result = RAINBOW_SKIPPED;
                break;
            }
            if (!Rainbow_Service())
            {
                if (!g_finished)
                {
                    result = RAINBOW_ERR_READ;
                }
                break;
            }
        }
    }
    Rainbow_Stop();
    return result;
}

int Play_Video(uint32_t lba)
{
    return Play_Video_Options(lba, RAINBOW_PLAY_SKIPPABLE);
}

/* ----------------------------------------------------------- set-up */

/* KRAM mode, all of KRAM cleared, no BG fetching (so CPU writes run at full
   speed), SCSI and RAINBOW on page 0, ADPCM on page 1. */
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

    irq_disable();
    king_setup();
    tetsu_init();
    tetsu_set_palette(0, 0x0088);              /* black behind the movie */
    tetsu_set_priorities(7, 6, 5, 4, 3, 2, 1); /* unique priorities; RAINBOW 1 */
    show_plane(0);
    rainbow_setup();

    Disc_Init(linked_track_lba);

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

void Rainbow_Shutdown(void)
{
    int psw;

    if (!g_initialised)
    {
        return;
    }
    Rainbow_Stop();
    psw = irq_disable();
    king_reg(KREG_RB_CONTROL, 0);
    irq_set_mask(0xFF);
    g_initialised = 0;
    irq_restore(psw);
}
