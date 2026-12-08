/* main.c - mapbench: the tactics map renderer (maprend.c, 256-colour build) alone, timed on the console.
 *
 * A synthetic 24 x 24 map of raised tiles (deterministic), the tactics camera turning a step per picture and cycling its zooms,
 * 48 pictures drawn into a RAM frame together with the floor's 240 row records (mr_floor_row), as the game does each picture.
 * Results in RAM (read by `make fx-check`, see fx.txt):
 *   g_bench[0]  fields the 48 pictures' drawing took (lower is better; the checksum below is not timed)
 *   g_bench[1]  checksum of every picture and every floor row: must not change (same pictures)
 *   g_bench[2]  1 when done
 * Nothing is shown: the screen stays black. */
#include <stdint.h>
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/v810.h>
#include "maprend.h"

#define MW 24
#define MH 24
#define NTEX 6
#define NPIC 48

volatile uint32_t g_bench[4];
static volatile uint32_t g_fields;
static volatile uint32_t g_timing;               /* fields are counted only while this is set: the checksum is not timed */

static uint8_t g_height[MW * MH], g_wall[MW * MH], g_top[MW * MH];
static uint16_t g_tex[NTEX * MR_TEX * MR_TEX];
static uint8_t g_tex8[NTEX * MR_TEX * MR_TEX];
static uint8_t g_grey8[256], g_tint8[256];
static uint8_t g_fb[MR_W * MR_H];
static MrState g_st;

static inline __attribute__((always_inline)) void king_reg(unsigned reg, unsigned value)
{
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.h %1, 0x604[r0]" : : "r"((u16)reg), "r"((u16)value) : "memory");
}

static void field_irq(void)
{
    unsigned ar;
    __asm__ volatile ("in.h 0x600[r0], %0" : "=r"(ar));      /* acknowledges */
    if ((ar & 0x800u) && g_timing) g_fields++;
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)(ar & 0x7Fu)) : "memory");
}

static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 16; }

static void make_map(MrMap *m)
{
    int i, j, t;
    for (t = 0; t < NTEX; t++)
        for (j = 0; j < MR_TEX; j++)
            for (i = 0; i < MR_TEX; i++) {
                const uint32_t v = 16u + (uint32_t)((t * 37 + ((i ^ j) & 15) * 9 + (i * j) % 11) & 0xDF);
                g_tex8[(t * MR_TEX + j) * MR_TEX + i] = (uint8_t)(v ? v : 1u);
                g_tex[(t * MR_TEX + j) * MR_TEX + i] = (uint16_t)((v << 8) | 0x88u);
            }
    for (i = 0; i < 256; i++) { g_grey8[i] = (uint8_t)i; g_tint8[i] = (uint8_t)(i ^ 1); }
    for (i = 0; i < MW * MH; i++) {
        const uint32_t r = rnd() & 15u;
        g_height[i] = (uint8_t)(r < 6 ? 0 : r < 11 ? 16 : r < 14 ? 32 : 64);  /* 1/32 tile: floor, half, one, two tiles */
        g_wall[i] = (uint8_t)(2 * (rnd() % 2u));                             /* n lit, n + 1 shaded */
        g_top[i] = (uint8_t)(4 + rnd() % 2u);
    }
    m->w = MW; m->h = MH;
    m->height = g_height; m->wall = g_wall; m->top = g_top; m->tex = g_tex; m->tint = 0;
    m->tex8 = g_tex8; m->tint8[0] = 0; m->tint8[1] = g_tint8; m->tint8[2] = g_tint8; m->grey8 = g_grey8;
    m->rim8 = 1; m->empty8 = 2;
}

int main(void)
{
    MrMap map;
    MrCam cam;
    uint32_t sum = 0, f0;
    int pic, y, i;

    king_init();
    tetsu_init();
    tetsu_set_video_mode(TETSU_LINES_262, 0, TETSU_DOTCLOCK_5MHz, TETSU_COLORS_16, TETSU_COLORS_16, 0, 0, 0, 0, 0, 0, 0);
    make_map(&map);
    for (i = 0; i < MR_W * MR_H; i++) g_fb[i] = 0;
    for (y = 0; y < MR_H; y++) { g_st.rx[y][0] = 0; g_st.rx[y][1] = 0; }
    g_st.yield = 0; g_st.stop = 0; g_st.lim[0] = 0; g_st.lim[1] = 0; g_st.seen = 0;

    irq_set_handler(0xD, field_irq);
    irq_set_mask(0xFB);
    irq_set_level(8);
    king_reg(0x44, 8);
    king_reg(0x40, 2);
    irq_enable();

    f0 = g_fields;
    for (pic = 0; pic < NPIC; pic++) {
        g_timing = 1;
        mr_camera(&cam, (MW / 2) * 256 + 128, (MH / 2) * 256 + 128, pic * 21, pic % MR_ZOOMS);
        mr_clear8(g_fb, g_st.rx);
        mr_draw8(&g_st, g_fb, &map, &cam, 0, 0, pic % MW, (pic * 7) % MH, 0x8888, 0);
        for (y = 0; y < MR_H; y++) {                      /* the floor's rows, as the game builds its BG0 table */
            int32_t x, z, dx, dz;
            if (mr_floor_row(&cam, y, &x, &z, &dx, &dz)) sum = sum * 31u + (uint32_t)(x ^ (z << 3) ^ (dx << 7) ^ (dz << 11));
        }
        g_timing = 0;
        {                                                 /* (not timed: the bench's own check, not the renderer's work) */
            const uint32_t *w = (const uint32_t *)g_fb;
            for (i = 0; i < MR_W * MR_H / 4; i++) sum = (sum << 5 | sum >> 27) ^ w[i];
        }
    }
    g_bench[0] = g_fields - f0;
    g_bench[1] = sum;
    g_bench[2] = 1;
    for (;;) { }
}
