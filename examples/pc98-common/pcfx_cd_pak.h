#ifndef PCFX_CD_PAK_H
#define PCFX_CD_PAK_H

/* Simple chunked CD DMA bounce loader for APPENDed asset packs.
 *
 * Uses a caller-provided 4-byte-aligned RAM bounce buffer and a KING-owned
 * scratch KRAM region (default 0x08000, 8192 words = 16 KB).
 */

#include <pcfx/types.h>
#include <pcfx/king.h>
#include <eris/cd.h>

#ifndef PCFX_CD_CHUNK_BYTES
#define PCFX_CD_CHUNK_BYTES     16384u
#endif
#ifndef PCFX_CD_SCRATCH_WORD
#define PCFX_CD_SCRATCH_WORD    0x08000u
#endif
#ifndef PCFX_CD_SCRATCH_WORDS
#define PCFX_CD_SCRATCH_WORDS   8192u
#endif

typedef void (*pcfx_cd_sink_fn)(u32 byte_offset, const u8 *chunk, u32 chunk_bytes, void *user);

/* Stream `byte_len` bytes starting at `base_lba + sector_off` through `bounce`
 * and invoke `sink` for each chunk. Sector-aligned reads avoid seeking bugs.
 */
static inline int pcfx_cd_pak_stream(u32 base_lba, u32 sector_off, u32 byte_len,
                                     u8 *bounce, u32 bounce_bytes,
                                     pcfx_cd_sink_fn sink, void *user)
{
    u32 off = 0;
    if (!base_lba || !bounce || bounce_bytes < 2048u) return 0;
    while (off < byte_len) {
        u32 chunk = byte_len - off;
        if (chunk > bounce_bytes) chunk = bounce_bytes;
        /* eris_cd_read_dma expects sector-aligned transfers. */
        u32 read_bytes = (chunk + 2047u) & ~2047u;
        if (!eris_cd_read_dma(base_lba + sector_off + (off >> 11),
                              bounce, read_bytes,
                              PCFX_CD_SCRATCH_WORD, PCFX_CD_SCRATCH_WORDS)) {
            return 0;
        }
        if (sink) sink(off, bounce, chunk, user);
        off += chunk;
    }
    return 1;
}

#endif /* PCFX_CD_PAK_H */
