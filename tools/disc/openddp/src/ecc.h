/* ecc.h - CD-ROM sector encoder: sync, header, sub-header, EDC and
 * Reed-Solomon P/Q parity (ECMA-130 / Yellow Book / CD-ROM XA).
 * SPDX-License-Identifier: MIT
 */
#ifndef OPENDDP_ECC_H
#define OPENDDP_ECC_H

#include <stdint.h>

#define CD_SECTOR_RAW       2352
#define CD_SECTOR_MODE1     2048
#define CD_SECTOR_FORM1     2048
#define CD_SECTOR_FORM2     2324
#define CD_SECTOR_MODE2RAW  2336

/* XA sub-mode bits */
#define XA_SM_EOR   0x01
#define XA_SM_VIDEO 0x02
#define XA_SM_AUDIO 0x04
#define XA_SM_DATA  0x08
#define XA_SM_TRIG  0x10
#define XA_SM_FORM2 0x20
#define XA_SM_RT    0x40
#define XA_SM_EOF   0x80

void ecc_init(void);

/* Write sync + BCD header (absolute address = lba + 150) and mode byte. */
void cd_sector_header(uint8_t *sector, int32_t lba, uint8_t mode);

/* Build a complete 2352-byte Mode 1 sector from 2048 bytes of user data. */
void cd_encode_mode1(uint8_t *sector, int32_t lba, const uint8_t *data);

/* Build a complete Mode 2 Form 1 sector. subheader: 4 bytes
 * (file, channel, submode, coding) - written twice. data: 2048 bytes. */
void cd_encode_mode2_form1(uint8_t *sector, int32_t lba,
                           const uint8_t subheader[4], const uint8_t *data);

/* Build a complete Mode 2 Form 2 sector. data: 2324 bytes (may be NULL
 * for zero data). */
void cd_encode_mode2_form2(uint8_t *sector, int32_t lba,
                           const uint8_t subheader[4], const uint8_t *data);

/* Build a Mode 2 sector from 2336 bytes (sub-header + user data + EDC/ECC
 * area), recomputing EDC/ECC according to the form bit in the sub-header. */
void cd_encode_mode2_raw(uint8_t *sector, int32_t lba, const uint8_t *data2336);

/* Recompute EDC/ECC of a raw Mode 1/Mode 2 sector in place (header must be
 * set). Used to regenerate sectors whose address was changed. */
void cd_regenerate(uint8_t *sector);

/* Check EDC of a raw sector. Returns 1 if good, 0 if bad, -1 if not a data
 * sector or form 2 without EDC. */
int cd_check_edc(const uint8_t *sector);

/* Decode an address from a raw sector header. Returns LBA. */
int32_t cd_header_lba(const uint8_t *sector);

#endif
