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

#define SECTOR_BYTES       2048u
#define SECTOR_WORDS       1024u

#define BUS_REQ            0x20u      /* port 0x602: the drive requests a byte */
#define BUS_BSY            0x40u      /* port 0x602: the bus is busy */
#define BUS_SEL            0x02u

#define SPINS_SHORT        0x40000u
#define SPINS_LONG         0x4000000u /* a seek on a console can take 3 s */

#define SCSI_CMD_READ10        0x28u
#define SCSI_CMD_READ_TOC      0x43u
#define SCSI_CMD_REQUEST_SENSE 0x03u

#define MAX_DATA_TRACKS    8

static uint32_t g_linked_track_lba;
static uint32_t g_data_tracks[MAX_DATA_TRACKS];
static int      g_data_track_count;
static int      g_toc_read;              /* 1 once the TOC has been asked for */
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

/* ------------------------------------------------------------- SCSI bytes */

/*
 * Select the drive and hand it a command (the steps of eris_scsi_command,
 * without its long interrupts-off stretches). BUS FREE is waited for first: a
 * console's drive lets go of BSY a while after the last command's message
 * byte (libgamefx eris_scsi_command; SCSI test disc B08). 1 = sent.
 */
static int drive_command(const uint8_t *cdb, int length)
{
    uint32_t spins = SPINS_SHORT;
    volatile int settle;
    int i;

    (void)bus_wait(BUS_BSY | BUS_SEL, 0);

    king_write(3, 0);
    king_write(0, 0x84);                 /* our id and the drive's on the bus */
    king_write(1, 1);
    for (settle = 0; settle < 8; settle++)
    {
    }
    king_write(1, 5);                    /* SEL */
    if (!bus_wait(BUS_BSY, BUS_BSY))
    {
        return 0;
    }
    king_write(1, 0);

    while (eris_scsi_get_phase() != SCSI_PHASE_COMMAND)
    {
        if (--spins == 0)
        {
            return 0;
        }
    }

    king_write(3, 2);
    for (i = 0; i < length; i++)
    {
        if (!bus_wait(BUS_REQ, BUS_REQ))
        {
            return 0;
        }
        king_write(0, cdb[i]);           /* the byte, then ACK */
        king_write(1, 1);
        king_write(1, 0x11);
        if (!bus_wait(BUS_REQ, 0))
        {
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
    uint32_t spins = SPINS_SHORT;
    unsigned lines;
    unsigned data;
    int psw;

    for (;;)
    {
        lines = bus_lines();
        if (!(lines & BUS_BSY))
        {
            return -1;
        }
        if (lines & BUS_REQ)
        {
            break;
        }
        if (--spins == 0)
        {
            return -1;
        }
    }

    /* Read while REQ is up: the drive sets the phase lines before it. */
    if ((int)eris_scsi_get_phase() != phase)
    {
        return 0;
    }

    psw = irq_disable();
    data = king_read_raw(0);
    king_write_raw(1, 0x10);             /* ACK */
    irq_restore(psw);

    (void)bus_wait(BUS_REQ, 0);
    king_write(1, 0);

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

static void drive_eat_data_in(void)
{
    uint8_t byte;

    while (drive_byte_in(SCSI_PHASE_DATA_IN, &byte) == 1)
    {
    }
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
    (void)drive_byte_in(SCSI_PHASE_MESSAGE_IN, &message);
    return status;
}

/* To BUS FREE: whatever the drive still has to say is read and dropped. */
static void drive_drain(void)
{
    uint32_t spins = SPINS_SHORT;

    while (spins--)
    {
        const scsi_phase phase = eris_scsi_get_phase();

        if (phase == SCSI_PHASE_BUS_FREE)
        {
            return;
        }
        if (phase == SCSI_PHASE_STATUS)
        {
            (void)drive_status();
        }
        else if (phase == SCSI_PHASE_DATA_IN)
        {
            drive_eat_data_in();
        }
    }
}

/* The final status of a command: GOOD is 0; -1 when none came. */
static int drive_finish(uint32_t spins)
{
    int status = -1;

    while (spins-- && status < 0)
    {
        const scsi_phase phase = eris_scsi_get_phase();

        if (phase == SCSI_PHASE_BUS_FREE)
        {
            return 0;
        }
        if (phase == SCSI_PHASE_STATUS)
        {
            status = drive_status() & 0xFF;
        }
        else if (phase == SCSI_PHASE_DATA_IN)
        {
            drive_eat_data_in();
        }
    }
    return status;
}

/*
 * eris_scsi_finish_dma's register walk without its drain: REG.0B EN = 0
 * (disarm), 5380 MODE 3 -> 1 -> 0 (the S.DMA release), REG.03 = 0. The status
 * and message bytes that follow are read a byte at a time, interrupts on.
 */
static void dma_disarm(void)
{
    king_write_raw(0x0B, 0);
    king_write_raw(0x02, 3);
    king_write_raw(0x02, 1);
    king_write_raw(0x02, 0);
    king_write_raw(0x03, 0);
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

int Disc_ReadToKram(uint32_t lba, uint32_t word, uint32_t sectors, int page)
{
    const uint32_t page_bit = page ? 0x80000000u : 0u;
    const uint16_t sentinel = (uint16_t)(0x5AA5u ^ lba);
    const uint32_t last_word = word + sectors * SECTOR_WORDS - 1u;
    uint8_t cdb[10];
    uint32_t spins;
    uint32_t k;
    scsi_phase phase = SCSI_PHASE_ILLEGAL;
    unsigned saved_pages;
    int psw;
    int status;

    if (sectors == 0 || sectors > 0xFFFFu)
    {
        return 0;
    }

    /* A sentinel in the first word of every sector and in the last word: a
       short transfer leaves one of them standing. */
    for (k = 0; k < sectors; k++)
    {
        kram_poke(page_bit | (word + k * SECTOR_WORDS), sentinel);
    }
    kram_poke(page_bit | last_word, sentinel);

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
        drive_drain();
        return 0;
    }

    for (spins = SPINS_LONG; spins; spins--)
    {
        phase = eris_scsi_get_phase();
        if (phase == SCSI_PHASE_DATA_IN || phase == SCSI_PHASE_STATUS || phase == SCSI_PHASE_BUS_FREE)
        {
            break;
        }
    }
    if (phase != SCSI_PHASE_DATA_IN)
    {
        drive_drain();
        return 0;
    }

    /* Route the SCSI engine to the page and arm one count-0 DMA: it runs
       until the drive leaves DATA IN. */
    psw = irq_disable();
    saved_pages = king_read_raw(0x0F);
    king_write_raw(0x0F, (saved_pages & ~0xFu) | (page ? 1u : 0u));
    eris_scsi_begin_dma(word, 0);
    irq_restore(psw);

    for (spins = SPINS_LONG; spins && eris_scsi_get_phase() == SCSI_PHASE_DATA_IN; spins--)
    {
    }

    /* Only the SCSI's nibble goes back: the field interrupt may have moved the
       RAINBOW's meanwhile. */
    psw = irq_disable();
    dma_disarm();
    king_write_raw(0x0F, (king_read_raw(0x0F) & ~0xFu) | (saved_pages & 0xFu));
    irq_restore(psw);

    status = drive_finish(SPINS_LONG);
    if (status != 0)
    {
        drive_drain();
        return 0;
    }

    for (k = 0; k < sectors; k++)
    {
        if (kram_peek(page_bit | (word + k * SECTOR_WORDS)) == sentinel)
        {
            return 0;
        }
    }
    return kram_peek(page_bit | last_word) != sentinel;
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
        scsi_phase phase = SCSI_PHASE_ILLEGAL;
        uint32_t spins;

        for (spins = SPINS_LONG; spins; spins--)
        {
            phase = eris_scsi_get_phase();
            if (phase == SCSI_PHASE_DATA_IN || phase == SCSI_PHASE_STATUS || phase == SCSI_PHASE_BUS_FREE)
            {
                break;
            }
        }
        if (phase == SCSI_PHASE_DATA_IN)
        {
            got = drive_data_in(buffer, capacity);
        }
        status = drive_finish(SPINS_LONG);
        if (status == 2)                       /* CHECK CONDITION */
        {
            static const uint8_t request_sense[6] = { SCSI_CMD_REQUEST_SENSE, 0, 0, 0, 18, 0 };
            uint8_t sense[18];

            if (drive_command(request_sense, 6))
            {
                (void)drive_data_in(sense, sizeof sense);
            }
            (void)drive_finish(SPINS_LONG);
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

    if (!g_toc_read)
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
    }
}
