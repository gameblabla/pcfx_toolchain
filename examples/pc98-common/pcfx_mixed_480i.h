#ifndef PCFX_MIXED_480I_H
#define PCFX_MIXED_480I_H

/* Verified 7-MHz mixed-grid 480i runtime helpers for PC-98 -> PC-FX ports.
 *
 * Distilled from examples/1024x480_example/source/tetsu-hires-480i/src/main.c
 * and the HuC6261/HuC6270/HuC6272 rules in PCFX_Skills:
 *   - 7 MHz dot clock runs on a 1024-tick mixer grid:
 *       * KING/RAINBOW: 256 dots wide (4 ticks/dot) -- NEVER 512 or 1024 wide.
 *       * VDC0 / VDC1:  341 visible dots (3 ticks/dot), 44 tiles (352 px) in BAT.
 *   - king_set_bg_size(bg, HEIGHT, WIDTH, sub_h, sub_w) takes HEIGHT BEFORE WIDTH.
 *   - For 8bpp KING KRAM, each 16-bit word packs two pixels:
 *       high byte (bits 15..8) = left / even-x pixel
 *       low  byte (bits  7..0) = right / odd-x pixel
 *   - Every enabled Tetsu plane MUST have a unique priority (0..7).
 *   - VDC1 (chip 1, lower VDC) sets VDB7 (0x8000) in its BAT for 256-col mode.
 */

#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/vdc.h>

#ifndef PCFX_480I_KING_BASE_WORD
#define PCFX_480I_KING_BASE_WORD   0x20000u /* Bank B (240 rows + 16 gap + 240 rows) */
#endif
#ifndef PCFX_480I_VDC_TILE_WORD
#define PCFX_480I_VDC_TILE_WORD    0x1000u  /* Tile ID 0x100 (avoids BAT overlap) */
#endif
#ifndef PCFX_480I_VDC_BLANK_TILE
#define PCFX_480I_VDC_BLANK_TILE   0x0F00u  /* VRAM 0xF000, cleared by vdc_init */
#endif
#ifndef PCFX_480I_VDC_TILES_W
#define PCFX_480I_VDC_TILES_W      44u      /* 352 px = 44 x 8px tiles */
#endif
#ifndef PCFX_480I_VDC_TILES_H
#define PCFX_480I_VDC_TILES_H      30u      /* 240 lines/field = 30 x 8px rows */
#endif

typedef enum pcfx_480i_king_mode {
    PCFX_480I_KING_NONE = 0,
    PCFX_480I_KING_8BPP = 1,
    PCFX_480I_KING_16M  = 2
} pcfx_480i_king_mode_t;

/* Tetsu raster counter double-read guard (hardware quirk). */
static inline unsigned pcfx_stable_raster(void)
{
    unsigned a, b;
    do {
        a = (unsigned)tetsu_get_raster();
        b = (unsigned)tetsu_get_raster();
    } while (a != b);
    return a;
}

/* Latch KRAM write port once and stream little-endian u16 words (raw pre-packed data). */
static inline void pcfx_kram_write_block(u32 dst_word, const u8 *src, u32 word_count)
{
    king_set_kram_write(dst_word, 1);
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)0x000e));
    while (word_count--) {
        u16 w = (u16)(src[0] | ((u16)src[1] << 8));
        __asm__ volatile ("out.h %0, 0x604[r0]" : : "r"(w));
        src += 2;
    }
}

/* Write chunky 8bpp pixels (256-wide row) to KING KRAM using the verified
 * PC-FX byte-lane order: left (even-x) pixel in HIGH byte, right (odd-x) in LOW byte.
 */
static inline void pcfx_kram_write_8bpp_pixels(u32 dst_word, const u8 *px, u32 pixel_count)
{
    u32 pairs = pixel_count >> 1;
    king_set_kram_write(dst_word, 1);
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)0x000e));
    while (pairs--) {
        u16 w = (u16)(((u16)px[0] << 8) | (u16)px[1]);
        __asm__ volatile ("out.h %0, 0x604[r0]" : : "r"(w));
        px += 2;
    }
}

static inline void pcfx_vdc_write_block(unsigned chip, u16 dst_word,
                                        const u8 *src, unsigned word_count)
{
    vdc_set_vram_write((int)chip, dst_word);
    while (word_count--) {
        vdc_vram_write((int)chip, (u16)(src[0] | ((u16)src[1] << 8)));
        src += 2;
    }
}

/* Configure a 64x64 BAT with 2 distinct 240-line fields separated by a 16-line gap:
 *   field 0: BAT rows  0..29 (Y   0..239)
 *   field 1: BAT rows 32..61 (Y 256..495)
 */
static inline void pcfx_480i_setup_vdc_bat(unsigned chip, int dual_256_expand)
{
    unsigned ty, tx;
    vdc_setreg((int)chip, VDC_REG_MWR, VDC_MWR_SCREEN_64x64);
    vdc_set_vram_write((int)chip, 0);
    for (ty = 0; ty < 64u; ++ty) {
        unsigned field = (ty >= 32u) ? 1u : 0u;
        unsigned fieldrow = field ? (ty - 32u) : ty;
        for (tx = 0; tx < 64u; ++tx) {
            u16 bat = (u16)PCFX_480I_VDC_BLANK_TILE;
            if (fieldrow < PCFX_480I_VDC_TILES_H && tx < PCFX_480I_VDC_TILES_W) {
                unsigned tile = field * (PCFX_480I_VDC_TILES_H * PCFX_480I_VDC_TILES_W)
                              + fieldrow * PCFX_480I_VDC_TILES_W + tx;
                bat = (u16)((PCFX_480I_VDC_TILE_WORD >> 4) + tile);
                if (dual_256_expand && chip == 1u) {
                    bat |= 0x8000u; /* VDB7=1 on lower VDC enables 256-col nibble combine */
                }
            }
            vdc_vram_write((int)chip, bat);
        }
    }
    vdc_set_scroll((int)chip, 0, 0);
    vdc_setreg((int)chip, VDC_REG_CR, VDC_CR_BB);
}

static inline void pcfx_480i_setup_king(pcfx_480i_king_mode_t mode, u32 base_word)
{
    u16 micro[16];
    unsigned i;
    for (i = 0; i < 16u; ++i) micro[i] = KING_CODE_NOP;

    if (mode == PCFX_480I_KING_NONE) {
        king_set_bg_mode(KING_BGMODE_NONE, 0, 0, 0);
        king_set_bg_prio(KING_BGPRIO_HIDE, KING_BGPRIO_HIDE,
                         KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, 0);
        return;
    }

    if (mode == PCFX_480I_KING_16M) {
        for (i = 0; i < 8u; ++i) micro[i + 8u] = (u16)(KING_CODE_BG0_CG_0 + i);
        king_set_bg_mode(KING_BGMODE_16M, 0, 0, 0);
    } else {
        /* Slots 0..7 fetch from the lower KRAM bank, 8..15 from the upper (word 0x20000 on). */
        const unsigned slot = (base_word & 0x20000u) ? 8u : 0u;
        for (i = 0; i < 4u; ++i) micro[slot + i] = (u16)(KING_CODE_BG0_CG_0 + i);
        king_set_bg_mode(KING_BGMODE_256_PAL, 0, 0, 0);
    }

    king_disable_microprogram();
    king_write_microprogram(micro, 0, 16);
    king_enable_microprogram();

    /* HEIGHT (512 = 240 + 16 gap + 240) BEFORE WIDTH (256 max on KING). */
    king_set_bg_size(KING_BG0, KING_BGSIZE_512, KING_BGSIZE_256,
                     KING_BGSIZE_512, KING_BGSIZE_256);
    king_set_bat_cg_addr(KING_BG0, 0, base_word >> 10);
    king_set_bat_cg_addr(KING_BG0SUB, 0, base_word >> 10);
    king_set_scroll(KING_BG0, 0, 0);
    king_set_scroll(KING_BG0SUB, 0, 0);
    king_set_bg_prio(KING_BGPRIO_0, KING_BGPRIO_HIDE,
                     KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, 0);
}

static inline void pcfx_480i_set_tetsu(int show_vdc_bg, int show_vdc_spr,
                                       int show_king_bg0, int show_rainbow,
                                       int half_dot)
{
    tetsu_set_video_mode(
        half_dot ? TETSU_LINES_INTERLACED_HALFDOT : TETSU_LINES_INTERLACED,
        0,
        TETSU_DOTCLOCK_7MHz,
        TETSU_COLORS_256,
        TETSU_COLORS_16,
        show_vdc_bg,
        show_vdc_spr,
        show_king_bg0,
        0, 0, 0,
        show_rainbow);
}

/* Field 0 shows the even rows of the 480 (0, 2, ..; stored from Y=0), field 1 the odd ones (Y=256). */
static inline void pcfx_480i_select_field(unsigned field)
{
    const u16 offset = field ? 256u : 0u;
    vdc_set_scroll(VDC0, 0, offset);
    vdc_set_scroll(VDC1, 0, offset);
    king_set_scroll(KING_BG0, 0, (s16)offset);
}

/* Initialize KING + Tetsu + dual VDCs in safe blank state for 7MHz 480i. */
static inline void pcfx_480i_init_blank(void)
{
    king_init();
    king_set_kram_mode(1);
    tetsu_init();
    vdc_init_7MHz(VDC0);
    vdc_init_7MHz(VDC1);
    king_set_kram_pages(1, 0, 0, 0);
    king_set_bg_mode(KING_BGMODE_NONE, 0, 0, 0);
    king_set_bg_prio(KING_BGPRIO_HIDE, KING_BGPRIO_HIDE,
                     KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, 0);
    /* Unique priorities 7..1: VDC BG > VDC SPR > BG0 > BG1 > BG2 > BG3 > RAINBOW. */
    tetsu_set_priorities(7, 6, 5, 4, 3, 2, 1);
    tetsu_set_vdc_palette(0, 0);
    tetsu_set_king_palette(0, 0, 0, 0);
}

#endif /* PCFX_MIXED_480I_H */
