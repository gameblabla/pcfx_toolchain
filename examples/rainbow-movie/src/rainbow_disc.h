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
 *   - Bulk data goes straight into KRAM by ONE READ(10) drained by ONE
 *     count-0 KING SCSI DMA, the only DMA shape with a good real-hardware
 *     record (vendor/libgamefx eris/cd.h, eris_cd_read_kram). A sentinel in
 *     every sector catches a short transfer.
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

/* Reads `sectors` 2048-byte sectors from `lba` into KRAM word `word` of KRAM
 * page `page` (0 or 1), by one count-0 KING SCSI DMA, interrupts on while the
 * drive works. The destination must not cross a 128K-word half. Only the
 * SCSI's nibble of KING register 0x0F is changed and put back. 1 = ok. */
int Disc_ReadToKram(uint32_t lba, uint32_t word, uint32_t sectors, int page);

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
