/*
 * rainbow_disc.h - disc access for the RAINBOW movie player.
 *
 * Everything the player needs from the CD drive, written so that a field
 * interrupt keeps running while the drive works:
 *
 *   - SCSI commands and the drive's answers go a byte at a time; only each
 *     byte's KING register sequence runs with interrupts off. (libgamefx's
 *     eris_scsi_* calls run a whole command or answer with interrupts off; on
 *     a console that held a line interrupt off long enough to show on screen:
 *     XenoSaga / FE_game, 2026-12-07.)
 *   - Each READ(10) uses counted KING DMA into KRAM. The field IRQ
 *     handler acknowledges DMA END. A sentinel pair detects short reads.
 *   - Data is found the way the BIOS finds the boot track: the drive's TOC
 *     first, the LBAs this program was linked with only as a fallback
 *     (Disc_Locate). A pressing plant may lay the disc out differently from
 *     the .cue (a 2-second gap added or dropped moves everything behind it).
 */
#ifndef RAINBOW_DISC_H
#define RAINBOW_DISC_H

#include <stdint.h>

/* How Disc_Locate found the data. */
typedef enum
{
    DISC_FOUND_NONE   = 0,
    DISC_FOUND_TOC    = 1,   /* the drive's TOC: first data track + linked offset */
    DISC_FOUND_LINKED = 2,   /* the absolute LBA the program was linked with */
    DISC_FOUND_SEARCH = 3    /* the linked LBA moved by a 2 s gap (150 sectors), or two */
} DiscFoundBy;

/* Checks one 2048-byte sector read from a candidate LBA: 1 = this is it. */
typedef int (*DiscSectorCheck)(const uint8_t *sector);

/* Once, before any other call: settles the SCSI bus the BIOS handed over.
 * linked_track_lba is the first sector of the data track as the program was
 * linked (the LBA of the boot program minus 2; 0 on a data-track-first disc). */
void Disc_Init(uint32_t linked_track_lba);

/* Reads `sectors` sectors at the selected block size from `lba` into KRAM word `word` of KRAM
 * page `page` (0 or 1), by counted KING SCSI DMA, interrupts on while the
 * drive works. The destination must not cross a 128K-word half. Only the
 * SCSI page bit of KING register 0x0F is changed and put back. 1 = ok. */
int Disc_ReadToKram(uint32_t lba, uint32_t word, uint32_t sectors, int page);

/* As above with checks for each eight sectors. The KING IRQ handler
 * acknowledges and records each counted transfer via Disc_DmaEnd. */
int Disc_ReadVerified(uint32_t lba, uint32_t word, uint32_t sectors, int page, const uint32_t *checks);
/* Where a read's sectors go. A layout numbers its sectors from 0; those
 * from `from` up to the next part's `from` go to KRAM page `page` from word
 * `word` on, one after another. A run of sectors in one part must stay
 * inside one 128K-word half. */
typedef struct
{
    uint32_t from;
    uint32_t word;
    uint32_t page;
} DiscPart;

/* Told, during the read and from the main thread, that the layout's sectors
 * before `sectors` are all in and checked. It may use KRAM (not the disc). */
typedef void (*DiscProgress)(uint32_t sectors);

/* Reads layout sectors first..first+sectors-1, the first of them at `lba`,
 * into the places `parts` gives, with `checks` for each eight from `first`
 * (a multiple of eight). Damaged groups are read again as in
 * Disc_ReadVerified. 1 = all in. */
int Disc_ReadLaidOut(uint32_t lba, uint32_t first, uint32_t sectors,
                     const DiscPart *parts, unsigned count,
                     const uint32_t *checks, DiscProgress progress);
/* As Disc_ReadLaidOut, but layout sector s goes to RAM at ram + s * the
 * block's words. Each eight sectors come by DMA into one of two eight-sector
 * places in KRAM from cursor `stage` (page in bit 31; all sixteen inside
 * one 128K-word half), and are copied out and checked in RAM while the next
 * eight come in. `first` is a multiple of eight; `checks` is required. */
int Disc_ReadToRam(uint32_t lba, uint32_t first, uint32_t sectors, uint32_t stage,
                   uint16_t *ram, const uint32_t *checks, DiscProgress progress);

/* Work to do while the drive is slow (a seek, a sector retried, a bus
 * recovery): called from the main thread inside the waits of every read,
 * every few hundred polls, never nested. It may use KRAM through the CPU
 * cursors, not the disc. 0 = none. */
void Disc_SetIdle(void (*work)(void));

void Disc_DmaEnd(void);
/* Handle a phase mismatch after any simultaneous DMA END. */
void Disc_ScsiIrq(void);

/* After reads that kept failing: waits for the drive to let go of the bus
 * (a bus reset only if it is still busy after 15 s), then has the next read
 * wait for TEST UNIT READY and check the block length. */
void Disc_Recover(void);

/* 1 if a read since the last call failed on the disc itself (the drive said
 * MEDIUM ERROR, or a group stayed damaged however often it was read again):
 * reading the same place again is unlikely to help. */
int Disc_MediaFault(void);

/* How long a group may take before the read gives up on it, in fields
 * (0: the default, 15 s, which waits out any drive retry). A shorter one
 * also has the drive retry a sector only a few times (set by the next
 * Disc_SetBlock) and resets a drive still busy when it runs out: for a
 * disc whose data is also elsewhere. */
void Disc_SetPatience(uint32_t fields);

/* Sets the drive's block length: 2324 reads Mode 2 Form 2 sectors' user data
 * (MODE SELECT, density 81h), 2048 puts the defaults back. Disc_ReadToKram
 * then lays sectors that many bytes apart. 1 = the drive took it. */
int Disc_SetBlock(uint32_t bytes);
uint32_t Disc_BlockWords(void);

/* The first sectors (INDEX 01) of the disc's data tracks, from the drive's
 * TOC; count of them, 0 when the TOC could not be read. Cached. */
int Disc_DataTracks(const uint32_t **lbas);

/* Where data linked at `linked_lba` is on this disc: the TOC first, then the
 * linked LBA, then a search 150 / 300 sectors round it. Each candidate's first
 * sector is read into `scratch_word` of KRAM page `scratch_page` and copied to
 * `sector` (2048 bytes) for `check`. Returns the LBA, 0 when not found;
 * *found_by says how. */
uint32_t Disc_Locate(uint32_t linked_lba, DiscSectorCheck check, uint8_t *sector,
                     uint32_t scratch_word, int scratch_page, DiscFoundBy *found_by);

/* Copies `bytes` (even) from KRAM word `word` of page `page` to RAM. */
void Disc_KramToRam(uint8_t *dst, uint32_t word, int page, uint32_t bytes);

#endif
