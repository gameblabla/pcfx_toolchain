/* ecc.c - CD-ROM sector encoder (EDC / RS-PC P and Q parity).
 * SPDX-License-Identifier: MIT
 *
 * EDC: 32 bit CRC, polynomial (x^16+x^15+x^2+1)(x^16+x^2+x+1), LSB first.
 * ECC: Reed-Solomon product code over GF(2^8), primitive polynomial
 *      x^8+x^4+x^3+x^2+1, P = (26,24) on 43 columns x 2, Q = (45,43) on
 *      26 diagonals x 2, as specified in ECMA-130 Annex A.
 */
#include "ecc.h"
#include <string.h>

static uint8_t  ecc_f_lut[256];
static uint8_t  ecc_b_lut[256];
static uint32_t edc_lut[256];
static int      ecc_ready;

void ecc_init(void)
{
    uint32_t i, j, edc;
    if (ecc_ready) return;
    for (i = 0; i < 256; i++) {
        j = (i << 1) ^ ((i & 0x80) ? 0x11D : 0);
        ecc_f_lut[i] = (uint8_t)j;
        ecc_b_lut[i ^ j] = (uint8_t)i;
        edc = i;
        for (j = 0; j < 8; j++)
            edc = (edc >> 1) ^ ((edc & 1) ? 0xD8018001u : 0);
        edc_lut[i] = edc;
    }
    ecc_ready = 1;
}

static uint32_t edc_compute(const uint8_t *src, size_t size)
{
    uint32_t edc = 0;
    while (size--)
        edc = (edc >> 8) ^ edc_lut[(edc ^ *src++) & 0xFF];
    return edc;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void ecc_block(const uint8_t *src, uint32_t major_count,
                      uint32_t minor_count, uint32_t major_mult,
                      uint32_t minor_inc, uint8_t *dest)
{
    uint32_t size = major_count * minor_count;
    uint32_t major, minor;
    for (major = 0; major < major_count; major++) {
        uint32_t index = (major >> 1) * major_mult + (major & 1);
        uint8_t a = 0, b = 0;
        for (minor = 0; minor < minor_count; minor++) {
            uint8_t t = src[index];
            index += minor_inc;
            if (index >= size) index -= size;
            a ^= t;
            b ^= t;
            a = ecc_f_lut[a];
        }
        a = ecc_b_lut[ecc_f_lut[a] ^ b];
        dest[major] = a;
        dest[major + major_count] = a ^ b;
    }
}

/* Compute P then Q parity over bytes 12..2351. For Mode 2 the header is
 * treated as zero while computing. */
static void ecc_generate(uint8_t *sector, int zero_header)
{
    uint8_t saved[4];
    if (zero_header) {
        memcpy(saved, sector + 12, 4);
        memset(sector + 12, 0, 4);
    }
    ecc_block(sector + 12, 86, 24, 2, 86, sector + 2076);
    ecc_block(sector + 12, 52, 43, 86, 88, sector + 2248);
    if (zero_header)
        memcpy(sector + 12, saved, 4);
}

static uint8_t bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static int unbcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }

void cd_sector_header(uint8_t *sector, int32_t lba, uint8_t mode)
{
    int32_t a = lba + 150;
    sector[0] = 0x00;
    memset(sector + 1, 0xFF, 10);
    sector[11] = 0x00;
    if (a < 0) a += 450000; /* lead-in addresses wrap */
    sector[12] = bcd((int)(a / 4500));
    sector[13] = bcd((int)((a / 75) % 60));
    sector[14] = bcd((int)(a % 75));
    sector[15] = mode;
}

int32_t cd_header_lba(const uint8_t *s)
{
    return (int32_t)unbcd(s[12]) * 4500 + unbcd(s[13]) * 75 + unbcd(s[14]) - 150;
}

void cd_encode_mode1(uint8_t *sector, int32_t lba, const uint8_t *data)
{
    ecc_init();
    cd_sector_header(sector, lba, 1);
    if (data) memcpy(sector + 16, data, 2048);
    else memset(sector + 16, 0, 2048);
    put_le32(sector + 2064, edc_compute(sector, 2064));
    memset(sector + 2068, 0, 8);
    ecc_generate(sector, 0);
}

void cd_encode_mode2_form1(uint8_t *sector, int32_t lba,
                           const uint8_t sh[4], const uint8_t *data)
{
    ecc_init();
    cd_sector_header(sector, lba, 2);
    memcpy(sector + 16, sh, 4);
    memcpy(sector + 20, sh, 4);
    sector[18] &= (uint8_t)~XA_SM_FORM2;
    sector[22] &= (uint8_t)~XA_SM_FORM2;
    if (data) memcpy(sector + 24, data, 2048);
    else memset(sector + 24, 0, 2048);
    put_le32(sector + 2072, edc_compute(sector + 16, 2056));
    ecc_generate(sector, 1);
}

void cd_encode_mode2_form2(uint8_t *sector, int32_t lba,
                           const uint8_t sh[4], const uint8_t *data)
{
    ecc_init();
    cd_sector_header(sector, lba, 2);
    memcpy(sector + 16, sh, 4);
    memcpy(sector + 20, sh, 4);
    sector[18] |= XA_SM_FORM2;
    sector[22] |= XA_SM_FORM2;
    if (data) memcpy(sector + 24, data, 2324);
    else memset(sector + 24, 0, 2324);
    put_le32(sector + 2348, edc_compute(sector + 16, 2332));
}

void cd_encode_mode2_raw(uint8_t *sector, int32_t lba, const uint8_t *d)
{
    ecc_init();
    cd_sector_header(sector, lba, 2);
    memcpy(sector + 16, d, 2336);
    cd_regenerate(sector);
}

void cd_regenerate(uint8_t *sector)
{
    ecc_init();
    switch (sector[15] & 3) {
    case 1:
        put_le32(sector + 2064, edc_compute(sector, 2064));
        memset(sector + 2068, 0, 8);
        ecc_generate(sector, 0);
        break;
    case 2:
        if (sector[18] & XA_SM_FORM2) {
            put_le32(sector + 2348, edc_compute(sector + 16, 2332));
        } else {
            put_le32(sector + 2072, edc_compute(sector + 16, 2056));
            ecc_generate(sector, 1);
        }
        break;
    default:
        break;
    }
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

int cd_check_edc(const uint8_t *sector)
{
    ecc_init();
    switch (sector[15] & 3) {
    case 1:
        return edc_compute(sector, 2064) == get_le32(sector + 2064);
    case 2:
        if (sector[18] & XA_SM_FORM2) {
            uint32_t e = get_le32(sector + 2348);
            if (e == 0) return -1;
            return edc_compute(sector + 16, 2332) == e;
        }
        return edc_compute(sector + 16, 2056) == get_le32(sector + 2072);
    default:
        return -1;
    }
}
