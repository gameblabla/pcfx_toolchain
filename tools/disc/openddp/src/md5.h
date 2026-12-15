/* md5.h - MD5 message digest (RFC 1321), independent implementation.
 * SPDX-License-Identifier: MIT
 */
#ifndef OPENDDP_MD5_H
#define OPENDDP_MD5_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[4];
    uint64_t count;          /* number of bytes processed */
    uint8_t  buffer[64];
} md5_ctx;

void md5_init(md5_ctx *ctx);
void md5_update(md5_ctx *ctx, const void *data, size_t len);
void md5_final(md5_ctx *ctx, uint8_t digest[16]);
void md5_hex(const uint8_t digest[16], char out[33]);

#endif
