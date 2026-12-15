/* cdtext.c - CD-Text (Sony lead-in R-W) pack encoder.
 * SPDX-License-Identifier: MIT
 *
 * Layout per SCSI MMC-3 Annex J: 18-byte packs
 *   [type][track#][seq#][dbcc|block<<4|charpos] [12 text bytes] [CRC hi][CRC lo]
 * followed by three 0x8F size-information packs.
 */
#include "cdtext.h"
#include <stdlib.h>
#include <string.h>

#define PACK 18

uint16_t cdtext_crc(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    size_t i;
    int b;
    for (i = 0; i < n; i++) {
        crc ^= (uint16_t)(p[i] << 8);
        for (b = 0; b < 8; b++)
            crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : (crc << 1));
    }
    return (uint16_t)~crc;
}

typedef struct {
    uint8_t *buf;
    int npacks;
    int counts[16];
} packer;

static int emit(packer *pk, int type, int track, int charpos,
                const uint8_t text[12])
{
    uint8_t *p;
    uint16_t crc;
    if (pk->npacks >= 256) return -1;
    p = pk->buf + (size_t)pk->npacks * PACK;
    p[0] = (uint8_t)type;
    p[1] = (uint8_t)track;
    p[2] = (uint8_t)pk->npacks;
    p[3] = (uint8_t)(charpos > 15 ? 15 : charpos);   /* block 0, SBCC */
    memcpy(p + 4, text, 12);
    crc = cdtext_crc(p, 16);
    p[16] = (uint8_t)(crc >> 8);
    p[17] = (uint8_t)crc;
    pk->npacks++;
    pk->counts[type & 15]++;
    return 0;
}

static int field_used(const cdtext_info *ci, int f)
{
    int t;
    for (t = 0; t <= ci->last_track; t++)
        if (ci->text[f][t] && ci->text[f][t][0]) return 1;
    return 0;
}

static int encode_field(packer *pk, const cdtext_info *ci, int f)
{
    uint8_t chunk[12];
    int fill = 0, chunk_track = 0, chunk_pos = 0;
    int t;
    for (t = 0; t <= ci->last_track; t++) {
        const char *s;
        size_t len, i;
        if (t > 0 && t < ci->first_track) continue;
        s = ci->text[f][t] ? ci->text[f][t] : "";
        len = strlen(s) + 1;            /* include terminator */
        for (i = 0; i < len; i++) {
            if (fill == 0) {
                chunk_track = t;
                chunk_pos = (int)i;
            }
            chunk[fill++] = (uint8_t)s[i];
            if (fill == 12) {
                if (emit(pk, 0x80 + f, chunk_track, chunk_pos, chunk)) return -1;
                fill = 0;
            }
        }
    }
    if (fill) {
        memset(chunk + fill, 0, (size_t)(12 - fill));
        if (emit(pk, 0x80 + f, chunk_track, chunk_pos, chunk)) return -1;
    }
    return 0;
}

uint8_t *cdtext_encode(const cdtext_info *ci, size_t *len)
{
    packer pk;
    uint8_t info[36];
    int f, i;

    memset(&pk, 0, sizeof pk);
    for (f = 0; f < CDT_FIELDS; f++)
        if (field_used(ci, f)) break;
    if (f == CDT_FIELDS) return NULL;

    pk.buf = calloc(259, PACK);
    if (!pk.buf) return NULL;
    for (f = 0; f < CDT_FIELDS; f++)
        if (field_used(ci, f) && encode_field(&pk, ci, f)) goto fail;
    if (pk.npacks + 3 > 256) goto fail;

    pk.counts[15] = 3;
    memset(info, 0, sizeof info);
    info[0] = 0x00;                       /* ISO 8859-1 */
    info[1] = (uint8_t)ci->first_track;
    info[2] = (uint8_t)ci->last_track;
    info[3] = 0x00;                       /* copyright flags */
    for (i = 0; i < 16; i++) info[4 + i] = (uint8_t)pk.counts[i];
    info[20] = (uint8_t)(pk.npacks + 3 - 1);  /* last seq# of block 0 */
    info[28] = (uint8_t)(ci->language ? ci->language : 0x09);
    for (i = 0; i < 3; i++) {
        /* emit() bumps counts[15]; it is already final in info[] */
        if (emit(&pk, 0x8F, i, 0, info + 12 * i)) goto fail;
    }
    *len = (size_t)pk.npacks * PACK + 1;  /* trailing NUL */
    pk.buf[*len - 1] = 0;
    return pk.buf;
fail:
    free(pk.buf);
    return NULL;
}
