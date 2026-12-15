/* HuC6261 7-MHz mixed-grid 480i still-picture experiment.
 * Reference hardware: 1995 C6261, §§2.2.3, 2.3, 2.6, 2.7, 2.10;
 * C6272_2 BG0 16M direct-CG microprogram schedule.
 *
 * KING BG0 provides full-color YUV422 256 x 480i, stored as 2 banks of
 * 240 rows with a gap on its 256 x 512 surface.
 * Both VDCs combine two 4-bpp 320 x 480i planes into an 8-bpp foreground,
 * chroma-key zero revealing KING, at the 3:4 mix-clock boundary intersections.
 * Neither source is a 1024-pixel framebuffer. The 1024-grid is a waveform
 * representation for offline optimization, not independently programmable RGB.
 */
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/vdc.h>
#include <pcfx/contrlr.h>
#include <eris/cd.h>
#include "lbas.h"
#include "still_meta.h"

#define KING_BASE_WORD       0x20000u  /* Bank B, as in KING 16M example. */
#define CD_CHUNK             16384u
#define CD_SCRATCH_WORD      0x08000u
#define CD_SCRATCH_WORDS     8192u
#define VDC_TILE_WORD_BASE   0x1000u
#define VDC_BAT_WIDTH        64u
#define VDC_BAT_HEIGHT       64u
#define VDC_TILES_W          44u
#define VDC_BLANK_TILE       0x0F00u  /* VRAM 0xF000, cleared by vdc_init */

/* V810 CD DMA bounce. The SCSI engine writes into KING-owned scratch KRAM. */
static u8 cd_bounce[CD_CHUNK] __attribute__((aligned(4)));

/* Latch the KRAM write port once for every block, not once per 16-bit word. */
static void kram_write_block(u32 dst, const u8 *src, u32 count)
{
    king_set_kram_write(dst, 1);
    __asm__ volatile ("out.h %0,0x600[r0]" : : "r"((u16)0x000e));
    while (count) {
        u16 w = (u16)(src[0] | ((u16)src[1] << 8));
        __asm__ volatile ("out.h %0,0x604[r0]" : : "r"(w));
        src += 2;
        --count;
    }
}

static void vdc_write_block(unsigned chip, u16 dst, const u8 *src, unsigned count)
{
    vdc_set_vram_write((int)chip, dst);
    for (unsigned j=0; j<count; ++j) {
        vdc_vram_write((int)chip, (u16)(src[0] | ((u16)src[1] << 8)));
        src += 2;
    }
}

static int load_image(void)
{
    /* Segments are sector-aligned: KING, VDC0, VDC1. Each CD chunk starts
     * on a 2048-byte boundary, as required for lba + sector addressing. */
    const u32 starts[3] = {0, KING_SECTORS, KING_SECTORS+VDC_SECTORS};
    const u32 lengths[3] = {KING_SECTORS*2048u,VDC_SECTORS*2048u,VDC_SECTORS*2048u};
    if (!BINARY_LBA_STILL_BIN) return 0;
    king_set_kram_pages(0,0,0,0);
    eris_cd_reset();
    for (unsigned which=0; which<3; ++which) {
        u32 off=0;
        while (off < lengths[which]) {
            u32 chunk = lengths[which]-off;
            if (chunk > CD_CHUNK) chunk = CD_CHUNK;
            if (!eris_cd_read_dma(BINARY_LBA_STILL_BIN+starts[which]+off/2048u,
                                  cd_bounce,chunk,CD_SCRATCH_WORD,CD_SCRATCH_WORDS))
                return 0;
            if (which == 0)
                kram_write_block(KING_BASE_WORD+off/2u,cd_bounce,chunk/2u);
            else {
                u32 total_word=off/2u;
                u32 valid=VDC_PATTERN_WORDS;
                if(total_word < valid) {
                    u32 words=chunk/2u;
                    if(words > valid-total_word) words=valid-total_word;
                    vdc_write_block(which-1,(u16)(VDC_TILE_WORD_BASE+total_word),cd_bounce,(unsigned)words);
                }
            }
            off+=chunk;
        }
    }
    return 1;
}

static void setup_vdc(unsigned chip)
{
    /* A 64x64 BAT: 44 columns of source tiles, 30 tile rows per field.
     * A 16-pixel gap separates field 0 (Y 0..239) and field 1 (Y 256..495).
     * 2640 distinct 8x8 4-bpp tiles x16 words = 42,240 VRAM words, plus
     * 4096 BAT words: all fits in each VDC's 65,536-word VRAM. */
    vdc_setreg(chip,VDC_REG_MWR,VDC_MWR_SCREEN_64x64);
    vdc_set_vram_write(chip,0);
    for (unsigned ty=0; ty<VDC_BAT_HEIGHT; ++ty) {
        for (unsigned tx=0; tx<VDC_BAT_WIDTH; ++tx) {
            /* BAT index zero would read the BAT itself as character
             * pattern data; use a cleared tile outside our image footprint. */
            u16 bat=VDC_BLANK_TILE;
            unsigned field=ty>=32;
            unsigned fieldrow=field ? ty-32 : ty;
            if(fieldrow<30 && tx<VDC_TILES_W) {
                unsigned tile=field*(30u*VDC_TILES_W)+fieldrow*VDC_TILES_W+tx;
                /* C6261 2.2.3: VDB7=1 in the lower VDC enables
                 * background 256-color nibble expansion.  The lower
                 * VDC is chip 1 in the C6261 pre-mixer.  Without bank 8,
                 * only a 16-color plane is selected, NOT expanded. */
                bat=(u16)(0x100u+tile) | (chip ? 0x8000u : 0u);
            }
            vdc_vram_write(chip,bat);
        }
    }
    vdc_set_scroll(chip,0,0);
    vdc_setreg(chip,VDC_REG_CR,VDC_CR_BB);
}

static void setup_king(void)
{
    u16 micro[16];
    for (unsigned j=0;j<16;j++) micro[j]=KING_CODE_NOP;
    /* Direct YUV 16M BG0 fetches from KRAM B in microprogram slots 8..15. */
    for (unsigned j=0;j<8;j++) micro[j+8]=(u16)(KING_CODE_BG0_CG_0+j);
    king_set_bg_mode(KING_BGMODE_16M,0,0,0);
    king_disable_microprogram();
    king_write_microprogram(micro,0,16);
    king_enable_microprogram();
    king_set_bg_size(KING_BG0,KING_BGSIZE_512,KING_BGSIZE_256,
                     KING_BGSIZE_512,KING_BGSIZE_256);
    king_set_bat_cg_addr(KING_BG0,0,KING_BASE_WORD>>10);
    king_set_bat_cg_addr(KING_BG0SUB,0,KING_BASE_WORD>>10);
    king_set_scroll(KING_BG0,0,0);
    king_set_scroll(KING_BG0SUB,0,0);
    king_set_bg_prio(KING_BGPRIO_0,KING_BGPRIO_HIDE,
                     KING_BGPRIO_HIDE,KING_BGPRIO_HIDE,0);
}

static unsigned stable_raster(void)
{
    unsigned a,b;
    do { a=(unsigned)tetsu_get_raster(); b=(unsigned)tetsu_get_raster(); } while (a!=b);
    return a;
}

static void select_field(unsigned field)
{
    /* C6261 O/E: odd=1, even=0. Hardware scanline phase is controlled by
     * TETSU; we only switch the content page at the start of vertical blank. */
    const u16 offset=field ? 0 : 256;
    vdc_set_scroll(VDC0,0,offset);
    vdc_set_scroll(VDC1,0,offset);
    king_set_scroll(KING_BG0,0,(s16)offset);
}

static void set_tetsu(unsigned half_shift,unsigned show_overlay)
{
    tetsu_set_video_mode(half_shift ? TETSU_LINES_INTERLACED_HALFDOT : TETSU_LINES_INTERLACED,
                         0,TETSU_DOTCLOCK_7MHz,
                         TETSU_COLORS_256,TETSU_COLORS_16,
                         show_overlay,0,1,0,0,0,0);
}

int main(void)
{
    unsigned last_field=2, last_buttons=0, show_overlay=1, half_shift=0;
    king_init();
    king_set_kram_mode(1);
    tetsu_init();
    vdc_init_7MHz(VDC0);
    vdc_init_7MHz(VDC1);
    /* 16M BG0 KRAM bank B; keep it hidden until all transfers finish. */
    king_set_kram_pages(1,0,0,0);
    king_set_bg_mode(KING_BGMODE_NONE,0,0,0);
    king_set_bg_prio(KING_BGPRIO_HIDE,KING_BGPRIO_HIDE,KING_BGPRIO_HIDE,KING_BGPRIO_HIDE,0);
    tetsu_set_priorities(7,6,5,4,3,2,1); /* VDC foreground above KING BG0 */
    tetsu_set_vdc_palette(0,0);
    /* Never write palette while active picture is visible. */
    for (unsigned i=0;i<256;i++) tetsu_set_palette((u16)i,still_palette[i]);
    if (!load_image()) for (;;) { }
    king_set_kram_pages(0,0,0,0);
    setup_vdc(VDC0);
    setup_vdc(VDC1);
    setup_king();
    contrlr_pad_init(0);
    set_tetsu(half_shift,show_overlay);
    /* Compare the mixed-grid output against KING alone with pad I. Enable
     * the undocumented-for-7MHz half-dot horizontal shift with pad II. */
    for (;;) {
        unsigned field=(unsigned)tetsu_get_field();
        unsigned raster=stable_raster();
        if(field!=last_field && raster<17) {
            unsigned buttons=(unsigned)contrlr_pad_read(0);
            if((buttons & JOY_I) && !(last_buttons & JOY_I)) show_overlay^=1;
            if((buttons & JOY_II) && !(last_buttons & JOY_II)) half_shift^=1;
            last_buttons=buttons;
            select_field(field);
            set_tetsu(half_shift,show_overlay);
            last_field=field;
        }
    }
}
