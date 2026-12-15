/* cdtext.h - CD-Text (Sony lead-in R-W) pack encoder.
 * SPDX-License-Identifier: MIT
 */
#ifndef OPENDDP_CDTEXT_H
#define OPENDDP_CDTEXT_H

#include <stddef.h>
#include <stdint.h>

#define CDT_MAX_TRACKS 99

/* Pack types we encode (index = type - 0x80). */
enum {
    CDT_TITLE = 0, CDT_PERFORMER, CDT_SONGWRITER, CDT_COMPOSER,
    CDT_ARRANGER, CDT_MESSAGE, CDT_FIELDS
};

typedef struct {
    int first_track, last_track;
    /* text[field][0] = album, text[field][n] = track n; NULL = absent.
     * Strings are ISO 8859-1. */
    const char *text[CDT_FIELDS][CDT_MAX_TRACKS + 1];
    int language;   /* 0x09 = English */
} cdtext_info;

/* CRC-CCITT as used in CD-Text packs (stored big-endian, inverted). */
uint16_t cdtext_crc(const uint8_t *p, size_t n);

/* Encode block 0. Returns malloc'd buffer of 18-byte packs plus a final
 * NUL byte (file layout used by common .cdt files); *len receives its
 * size. Returns NULL if no text field is set or on overflow (> 255 packs
 * per block). */
uint8_t *cdtext_encode(const cdtext_info *ci, size_t *len);

#endif
