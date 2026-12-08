/*
 * cube3d.c - rotating flat-shaded cube on PC-FX, 100% software 3D, drawn the
 * way the FE_game renderer draws (PCFX_Skills/pcfx-3d-rasterizer §8):
 *
 *   - KING BG0 in direct-colour 64K mode (Y8U4V4 per pixel, Y = 0 transparent):
 *     no palette, every face keeps its own hue and a smooth light level.
 *   - The picture is drawn into a RAM WORK FRAME, never into KRAM directly, and
 *     only the rows' changed extents are uploaded.
 *   - 480i FIELD-AWARE (default): the even field and the odd field each get
 *     their own 256x240 picture, the odd one sampled half a row lower. Both are
 *     ONE raster of 480 frame rows (row j sampled at picture y = (j + 1) / 2), so
 *     every edge is set up once for both pictures.
 *   - 240p PROGRESSIVE (button I, or -DCUBE_PROGRESSIVE): the same raster,
 *     even frame rows only; the two KRAM banks are the two buffers.
 *   - Each parity's picture lives in its own KRAM bank (A = 0x00000, B =
 *     0x20000). A CPU write into a bank the display fetches from waits for KING;
 *     into a bank nothing fetches from it runs at the full rate. So a picture is
 *     uploaded only while the display shows the OTHER bank in both fields.
 *   - A KING raster IRQ (line 8, vertical blank) is the per-field service: it
 *     writes the microprogram and BG0's CG address for the bank to show.
 *
 * Integer only. Build: make cd && make run; make hosttest (host oracle).
 */

#ifdef HOST_TEST
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef int16_t s16; typedef int32_t s32;
#else
#include <pcfx/types.h>
#include <pcfx/king.h>
#include <pcfx/tetsu.h>
#include <pcfx/contrlr.h>
#include <pcfx/v810.h>
#endif
#include "sin_table.h"

/* --------------------------------------------------------------- screen --- */
#define PIC_W        256                 /* one field's picture: 256 x 240    */
#define PIC_H        240
#define FRAME_H      (2 * PIC_H)         /* the work frame: both pictures woven */
#define BANK_WORDS   0x20000u            /* KRAM bank B starts at word 0x20000 */
#define CX           128                 /* screen centre, pixels             */
#define CY           120

/* ---------------------------------------------------------- fixed point --- */
typedef int32_t fx;                      /* Q16.16 */
#define FX_SHIFT 16
#define FX_ONE   (1 << FX_SHIFT)

/* 16.16 * 16.16 -> 16.16 with the V810's widening MUL (low word in the
 * register, high word in r30). The clobber and the early-clobber output are
 * both load-bearing: pcfx-3d-pipeline §1b. */
static inline fx fx_mul(fx a, fx b)
{
#ifdef HOST_TEST
    return (fx)(((int64_t)a * b) >> FX_SHIFT);
#else
    int lo, hi;
    __asm__ ("mul %2, %0\n\t"
             "mov r30, %1"
             : "=r"(lo), "=&r"(hi)
             : "r"(b), "0"(a)
             : "r30");
    return (int)(((unsigned)lo >> 16) | ((unsigned)hi << 16));
#endif
}

/* ------------------------------------------------------------- BAM trig --- */
#define BAM_MASK 1023                    /* binary angle: 1024 = one turn     */
static inline int fx_sin(int a) { return g_sin[a & BAM_MASK]; }
static inline int fx_cos(int a) { return g_sin[(a + 256) & BAM_MASK]; }

/* ------------------------------------------------------------ 3D types --- */
typedef struct { fx x, y, z; } vec3;
typedef struct { fx m[3][3]; } mat3;     /* v' = M v, m[col][row]             */
typedef struct { int32_t x, y; fx z; } pt2;   /* screen x y in Q8 pixels (1/256) */

static void mat_rot_x(mat3 *m, int bam)
{
    fx s = (fx)fx_sin(bam) * 256, c = (fx)fx_cos(bam) * 256;
    m->m[0][0] = FX_ONE; m->m[0][1] = 0;  m->m[0][2] = 0;
    m->m[1][0] = 0;      m->m[1][1] = c;  m->m[1][2] = s;
    m->m[2][0] = 0;      m->m[2][1] = -s; m->m[2][2] = c;
}

static void mat_rot_y(mat3 *m, int bam)
{
    fx s = (fx)fx_sin(bam) * 256, c = (fx)fx_cos(bam) * 256;
    m->m[0][0] = c; m->m[0][1] = 0;      m->m[0][2] = -s;
    m->m[1][0] = 0; m->m[1][1] = FX_ONE; m->m[1][2] = 0;
    m->m[2][0] = s; m->m[2][1] = 0;      m->m[2][2] = c;
}

static void mat_mul(const mat3 *a, const mat3 *b, mat3 *out)
{
    int c, r;
    for (c = 0; c < 3; c++)
        for (r = 0; r < 3; r++)
            out->m[c][r] = fx_mul(a->m[0][r], b->m[c][0])
                         + fx_mul(a->m[1][r], b->m[c][1])
                         + fx_mul(a->m[2][r], b->m[c][2]);
}

static vec3 v_transform(const mat3 *M, vec3 v)
{
    vec3 o;
    o.x = fx_mul(M->m[0][0], v.x) + fx_mul(M->m[1][0], v.y) + fx_mul(M->m[2][0], v.z);
    o.y = fx_mul(M->m[0][1], v.x) + fx_mul(M->m[1][1], v.y) + fx_mul(M->m[2][1], v.z);
    o.z = fx_mul(M->m[0][2], v.x) + fx_mul(M->m[1][2], v.y) + fx_mul(M->m[2][2], v.z);
    return o;
}

/* ------------------------------------------------------------ camera ---
 * Camera at the origin looking down +z, FOCAL pixels per unit at z = 1.
 * Screen coordinates are kept in Q8 (1/256 pixel): sub-pixel vertices are what
 * make the odd field's half-row offset (and slow rotation) look smooth. One
 * 32-bit divide per vertex per axis, none per row or pixel.             */
#define NEAR   (FX_ONE / 2)
#define FOCAL  112
#define CAMZ   (3 * FX_ONE)

static int project(vec3 v, pt2 *o)
{
    int32_t zq;
    if (v.z <= NEAR)
        return 0;                        /* near-plane reject: never divide by ~0 */
    zq = v.z >> 8;                       /* Q8 depth; |x| * FOCAL stays < 2^31  */
    o->x = CX * 256 + (v.x * FOCAL) / zq;
    o->y = CY * 256 - (v.y * FOCAL) / zq;
    o->z = v.z;
    return 1;
}

/* --------------------------------------------------------------- model --- */
static const vec3 cube_v[8] = {
    { -FX_ONE, -FX_ONE, -FX_ONE }, {  FX_ONE, -FX_ONE, -FX_ONE },
    {  FX_ONE,  FX_ONE, -FX_ONE }, { -FX_ONE,  FX_ONE, -FX_ONE },
    { -FX_ONE, -FX_ONE,  FX_ONE }, {  FX_ONE, -FX_ONE,  FX_ONE },
    {  FX_ONE,  FX_ONE,  FX_ONE }, { -FX_ONE,  FX_ONE,  FX_ONE },
};

/* Outward faces are clockwise on the screen (y grows downwards). The host
 * oracle (hosttest.c) checks the screen test against geometry every frame. */
static const int cube_faces[6][4] = {
    { 4, 5, 6, 7 },   /* +z */
    { 0, 3, 2, 1 },   /* -z */
    { 0, 4, 7, 3 },   /* -x */
    { 1, 2, 6, 5 },   /* +x */
    { 3, 7, 6, 2 },   /* +y */
    { 0, 1, 5, 4 },   /* -y */
};
static const int8_t face_n[6][3] = {
    { 0, 0, 1 }, { 0, 0, -1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 },
};
/* Face hues as Y8U4V4 (PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py): the light
 * scales Y, U and V are kept. Y = 0 is transparent in 64K mode, so a lit
 * colour is clamped to Y >= 1. */
static const u16 face_yuv[6] = { 0x6C6E, 0x8B64, 0x67C6, 0xC64A, 0xA493, 0x82AC };

/* --------------------------------------------------------- work frame ---
 * 256 x 480 Y8U4V4 words: frame row j is picture row j >> 1 of the parity j & 1
 * field. Zero (transparent) wherever nothing is drawn. rx[j] = the columns
 * [x0, x1) row j's drawn pixels lie in: what the next clear and upload cover. */
typedef struct { int16_t x0, x1; } span;
typedef u32 __attribute__((may_alias)) u32a;   /* two pixels per store */

static u16  g_fb[FRAME_H][PIC_W] __attribute__((aligned(4)));
static span g_rx[FRAME_H];               /* this picture's row extents        */

/* ------------------------------------------------------------ raster ---
 * A triangle walked over frame rows. Row j's centre is at picture y = (j + 1) / 2,
 * Q8: j * 128 + 128. Fill rule: a pixel or row is in when its centre is at or
 * right of / below the left / top edge and left of / above the right / bottom
 * one, the same formula for every edge, so two triangles sharing an edge
 * neither leave a crack nor draw a pixel twice.
 * pm, pv: a row is drawn when ((j ^ pv) & pm) == 0 (pm = 0: both parities;
 * pm = 1, pv = 0: the even rows only = the progressive picture).           */
static int32_t edge_step(int32_t dx, int32_t dy)  /* Q16 pixels per frame row */
{
    /* dx / dy * 2^15 (a frame row is half a picture row): FE_game's 32-bit
     * form, exact enough and no 64-bit divide (|dx| < 2^17: 512 pixels) */
    return dy > 0 ? ((dx * 16384) / dy) * 2 : 0;
}
static int32_t edge_at(int32_t x0, int32_t s, int32_t k) /* x (Q16) k Q8 rows below */
{
    return x0 * 256 + (int32_t)(((int64_t)s * k) >> 7);
}

static void span_fill(u16 *row, span *ext, int xs, int xe, u16 c)
{
    u32 pair;
    if (xs < 0) xs = 0;
    if (xe > PIC_W) xe = PIC_W;
    if (xs >= xe)
        return;
    if (xs < ext->x0) ext->x0 = (int16_t)xs;
    if (xe > ext->x1) ext->x1 = (int16_t)xe;
    if (xs & 1) row[xs++] = c;           /* then two pixels per 32-bit store  */
    pair = (u32)c | ((u32)c << 16);
    while (xs + 2 <= xe) { *(u32a *)(row + xs) = pair; xs += 2; }
    if (xs < xe) row[xs] = c;
}

static void tri_fill(pt2 a, pt2 b, pt2 c, u16 col, int pm, int pv)
{
    int32_t sac, sab, sbc, j, jm, je, xa, xb, ll;
    if (a.y > b.y) { pt2 t = a; a = b; b = t; }
    if (a.y > c.y) { pt2 t = a; a = c; c = t; }
    if (b.y > c.y) { pt2 t = b; b = c; c = t; }
    j  = (a.y - 1) >> 7;                 /* first frame row whose centre >= a.y */
    jm = (b.y - 1) >> 7;                 /* where b-c takes over from a-b       */
    je = (c.y - 1) >> 7;                 /* end (exclusive)                     */
    if (j < 0) j = 0;
    if (jm < j) jm = j;
    if (je > FRAME_H) je = FRAME_H;
    if (jm > je) jm = je;
    if (j >= je)
        return;
    sac = edge_step(c.x - a.x, c.y - a.y);
    sab = edge_step(b.x - a.x, b.y - a.y);
    sbc = edge_step(c.x - b.x, c.y - b.y);
    /* which side is the long edge a-c on, at b's height? */
    ll = (int32_t)(((int64_t)sac * (b.y - a.y)) >> 7) + a.x * 256 < b.x * 256;
    xa = edge_at(a.x, sac, j * 128 + 128 - a.y);     /* long edge at row j   */
    xb = edge_at(a.x, sab, j * 128 + 128 - a.y);     /* short edge at row j  */
    for (;;) {
        for (; j < jm; j++, xa += sac, xb += sab) {
            if ((j ^ pv) & pm) continue;
            {
                const int32_t l = ll ? xa : xb, r = ll ? xb : xa;
                span_fill(g_fb[j], &g_rx[j], (l + 0x7FFF) >> 16, (r + 0x7FFF) >> 16, col);
            }
        }
        if (jm >= je)
            break;
        xb = edge_at(b.x, sbc, j * 128 + 128 - b.y);  /* recomputed, not accumulated */
        sab = sbc;
        jm = je;
    }
}

/* Clear the RAM frame where the last picture was drawn (cheap: plain RAM). */
static void frame_clear(void)
{
    int j;
    for (j = 0; j < FRAME_H; j++) {   /* every row with pixels, whatever the mode */
        span *e = &g_rx[j];
        if (e->x1 > e->x0) {
            /* two pixels a store. The empty asm keeps clang from turning the
             * loop into a memset call: libgamefx's memset stores a byte at a
             * time, and that call was the hottest code of the program
             * (FE_game hit the same with its clear_frame). */
            u16 *row = g_fb[j];
            int x = e->x0 & ~1;
            u32a *p = (u32a *)(row + x), *q = (u32a *)(row + ((e->x1 + 1) & ~1));
            do { *p++ = 0; __asm__ volatile ("" : "+r"(p)); } while (p < q);
        }
        e->x0 = PIC_W; e->x1 = 0;        /* empty                              */
    }
}

/* --------------------------------------------------------------- scene --- */
typedef struct { int yaw, pitch; } pose;

/* Transform, light, cull, raster one pose into the work frame (pm/pv as above).
 * A convex mesh after back-face culling has no overlapping faces, so it needs
 * no depth sort and no coverage mask; FE_game's general renderer adds both
 * (pcfx-3d-rasterizer §8). Returns the number of visible faces.            */
static int render_pose(const pose *ps, int pm, int pv)
{
    mat3 mr, my, rot;
    pt2 scr[8];
    int i, f, nvis = 0;
    mat_rot_x(&mr, ps->pitch);
    mat_rot_y(&my, ps->yaw);
    mat_mul(&my, &mr, &rot);
    for (i = 0; i < 8; i++) {
        vec3 v = v_transform(&rot, cube_v[i]);
        v.z += CAMZ;
        if (!project(v, &scr[i]))
            return 0;
    }
    frame_clear();
    for (f = 0; f < 6; f++) {
        const int *q = cube_faces[f];
        pt2 p0 = scr[q[0]], p1 = scr[q[1]], p2 = scr[q[2]], p3 = scr[q[3]];
        int64_t cross = (int64_t)(p1.x - p0.x) * (p2.y - p0.y)
                      - (int64_t)(p2.x - p0.x) * (p1.y - p0.y);
        fx nz;
        int32_t y, lvl;
        if (cross <= 0)
            continue;                    /* back face (or edge-on)             */
        nvis++;
        /* view-space normal z: one column of the matrix, no normal transform */
        nz = rot.m[0][2] * face_n[f][0] + rot.m[1][2] * face_n[f][1] + rot.m[2][2] * face_n[f][2];
        lvl = 80 + ((-nz) >> 9);         /* 80 .. 208 of 256                  */
        if (lvl > 256) lvl = 256;
        y = (int32_t)((face_yuv[f] >> 8) * lvl) >> 8;
        if (y < 1) y = 1;                /* Y = 0 would be transparent         */
        {
            const u16 col = (u16)((y << 8) | (face_yuv[f] & 0xFF));
            tri_fill(p0, p1, p2, col, pm, pv);
            tri_fill(p0, p2, p3, col, pm, pv);
        }
    }
    return nvis;
}

/* =================================================================== *
 *  Everything below talks to the hardware.                            *
 * =================================================================== */
#ifndef HOST_TEST

static inline __attribute__((always_inline)) void king_reg(unsigned reg, unsigned value)
{
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.h %1, 0x604[r0]"
                      : : "r"((u16)reg), "r"((u16)value) : "memory");
}

/* KRAM write address (KING register 0x0D, increment in bits 27..18), then
 * select KRAM data (0x0E) and stream words to 0x604. Inline: no call per run. */
static inline __attribute__((always_inline)) void kram_seek(u32 addr)
{
    const u32 cmd = addr | (1u << 18);
    __asm__ volatile ("out.h %0, 0x600[r0]\n\tout.w %1, 0x604[r0]\n\tout.h %2, 0x600[r0]"
                      : : "r"((u16)0x0D), "r"(cmd), "r"((u16)0x0E) : "memory");
}

/* ------------------------------------------------- the per-field service ---
 * KRAM holds four 256x256 64K pictures: slot (bank, buf) at bank * 0x20000 +
 * buf * 0x10000. g_shown[p] is the slot fields of parity p show. The main loop
 * puts the next pair in g_next[] and sets g_flip; the IRQ (vertical blank, line
 * 8) applies both at once and clears g_flip, so the two fields always show two
 * pictures of the same instant, and a slot is never written while shown.     */
#define SLOT(bank, buf) ((u32)(bank) * BANK_WORDS + (u32)(buf) * 0x10000u)
static volatile u32 g_shown[2], g_next[2];
static volatile u32 g_flip;
static volatile u32 g_cur;               /* the bank the current field fetches */
volatile u32 g_fields;                   /* fields serviced                    */
volatile u32 g_rendered_frames;          /* pictures completed                 */
#define RASTER_LINE 8                    /* vertical blank: the picture starts at 22 */

static void field_irq(void)
{
    unsigned ar, field, bank, j;
    u32 addr;
    __asm__ volatile ("in.h 0x600[r0], %0" : "=r"(ar));   /* the interrupted select; acknowledges */
    if (ar & 0x800u) {                   /* the raster IRQ (another KING cause is not the field's) */
        field = (unsigned)tetsu_get_field() & 1u;
        /* g_flip 2 (480i) waits for an even field: a pair is then shown even
         * field first, as one interlaced frame; 1 (240p) applies at once */
        if (g_flip == 1 || (g_flip == 2 && field == 0)) {
            g_shown[0] = g_next[0]; g_shown[1] = g_next[1]; g_flip = 0;
        }
        addr = g_shown[field];
        bank = addr >> 17;
        king_reg(0x15, 0);               /* microprogram off while it is written */
        king_reg(0x13, 0);
        __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)0x14) : "memory");
        for (j = 0; j < 16; j++) {       /* a slot reads the bank it sits in: 0..7 A, 8..15 B */
            const unsigned code = (j >> 3) == bank ? (unsigned)KING_CODE_BG0_CG_0 + (j & 7u)
                                                   : (unsigned)KING_CODE_NOP;
            __asm__ volatile ("out.h %0, 0x604[r0]" : : "r"((u16)code) : "memory");
        }
        king_reg(0x15, 1);
        king_reg(0x21, addr >> 10);      /* BG0 CG address, 1024-word units    */
        king_reg(0x23, addr >> 10);      /* BG0SUB follows BG0                 */
        king_reg(0x44, RASTER_LINE);
        g_cur = bank;
        g_fields++;
    }
    __asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)(ar & 0x7Fu)) : "memory");
}

/* Upload parity p's rows (frame rows 2r + p) into slot `addr`: per row the
 * union of what the slot holds and what the frame holds, so the old picture's
 * pixels are overwritten by the frame's zeros. One seek per changed row.
 * The slot is not shown; its bank may be (the other buffer): then each word
 * waits for KING in the active display, so the caller writes the bank the
 * current field does not fetch first.                                      */
static span g_kx[4][PIC_H];              /* what each slot holds, per row      */
static void upload(u32 addr, int p)
{
    span *kx = g_kx[addr >> 16];
    int r;
    for (r = 0; r < PIC_H; r++) {
        const span n = g_rx[2 * r + p];
        span *k = &kx[r];
        int a = k->x0 < n.x0 ? k->x0 : n.x0, b = k->x1 > n.x1 ? k->x1 : n.x1;
        const u16 *src, *end;
        if (a >= b) continue;
        kram_seek(addr + (u32)r * PIC_W + (u32)a);
        src = g_fb[2 * r + p] + a; end = g_fb[2 * r + p] + b;
        do __asm__ volatile ("out.h %0, 0x604[r0]" : : "r"(*src) : "memory");
        while (++src < end);
        *k = n;
    }
}

static void flip(u32 even, u32 odd, int at_even_field)
{
    g_next[0] = even; g_next[1] = odd;
    g_flip = at_even_field ? 2u : 1u;
}
static void flip_wait(void) { while (g_flip) { } }   /* the old front is free after this */

static void kram_zero(u32 addr, u32 n)
{
    kram_seek(addr);
    while (n--) __asm__ volatile ("out.h %0, 0x604[r0]" : : "r"((u16)0) : "memory");
}

static void set_tetsu(int progressive)
{
    tetsu_set_video_mode(progressive ? TETSU_LINES_262 : TETSU_LINES_INTERLACED, 0,
                         TETSU_DOTCLOCK_5MHz, TETSU_COLORS_16, TETSU_COLORS_16,
                         0, 0, 1, 0, 0, 0, 0);   /* KING BG0 only */
}

int main(void)
{
    u16 mp[16];
    pose ps = { 0, 32 };
    unsigned j, buf = 0, pbank = 0, last_pad = 0;
#ifdef CUBE_PROGRESSIVE
    int progressive = 1;
#else
    int progressive = 0;
#endif

    king_init();
    tetsu_init();
    king_set_kram_pages(0, 0, 0, 0);
    for (j = 0; j < 8; j++)  mp[j] = (u16)(KING_CODE_BG0_CG_0 + j);
    for (; j < 16; j++)      mp[j] = KING_CODE_NOP;
    king_disable_microprogram();
    king_set_bg_mode(KING_BGMODE_64K, 0, 0, 0);
    king_write_microprogram(mp, 0, 16);
    king_enable_microprogram();
    king_set_bg_size(KING_BG0, KING_BGSIZE_256, KING_BGSIZE_256,
                     KING_BGSIZE_256, KING_BGSIZE_256);
    king_set_bat_cg_addr(KING_BG0, 0, 0);
    king_set_bat_cg_addr(KING_BG0SUB, 0, 0);
    king_set_scroll(KING_BG0, 0, 0);
    king_set_scroll(KING_BG0SUB, 0, 0);
    king_set_bg_prio(KING_BGPRIO_0, KING_BGPRIO_HIDE, KING_BGPRIO_HIDE,
                     KING_BGPRIO_HIDE, 0);
    tetsu_set_palette(0, 0x0088);        /* backdrop (Y = 0 pixels show it): black */
    contrlr_pad_init(0);

    for (j = 0; j < 4; j++)              /* all four pictures empty           */
        kram_zero((u32)j * 0x10000u, PIC_W * PIC_H);
    for (j = 0; j < 4 * PIC_H; j++) { g_kx[j / PIC_H][j % PIC_H].x0 = PIC_W; g_kx[j / PIC_H][j % PIC_H].x1 = 0; }
    for (j = 0; j < FRAME_H; j++) { g_rx[j].x0 = PIC_W; g_rx[j].x1 = 0; }

    set_tetsu(progressive);
    g_shown[0] = SLOT(0, 0); g_shown[1] = SLOT(1, 0);
    irq_set_handler(0xD, field_irq);     /* level 13: KING (C handler, libgamefx's shim) */
    irq_set_mask(0xFB);                  /* only level 13                      */
    irq_set_level(8);
    king_reg(0x44, RASTER_LINE);         /* raster compare line               */
    king_reg(0x40, 2);                   /* KING raster IRQ on                */
    irq_enable();

    for (;;) {
        const unsigned pad = (unsigned)contrlr_pad_read(0);
        if ((pad & JOY_I) && !(last_pad & JOY_I)) {   /* switch 480i <-> 240p */
            progressive ^= 1;
            irq_disable();
            set_tetsu(progressive);
            irq_enable();
        }
        last_pad = pad;
        ps.yaw += 6;
        ps.pitch += 2;

        if (!progressive) {
            /* matched pair: both pictures of one instant from one 480-row
             * raster into the back slots, then flipped together */
            const unsigned back = buf ^ 1u;
            render_pose(&ps, 0, 0);      /* RAM only: overlaps the last flip */
            flip_wait();                 /* the back slots are no longer shown */
            {   /* the bank the field being scanned does not fetch first. The
                 * second then goes in while its bank IS fetched (the shown
                 * buffer beside it): each word waits for KING. pcfxemu: this
                 * beats waiting for its free field (2.90 vs 3.12 fields a
                 * picture); a console charges such a word more (~2.3 us under a
                 * 64K BG, lab-measured, against the emulator's ~1.6), so
                 * -DCUBE_WAIT_FREE_BANK is the variant to time on hardware. */
                const unsigned first = g_cur ^ 1u;
                upload(SLOT(first, back), (int)first);
#ifdef CUBE_WAIT_FREE_BANK
                while (g_cur == (first ^ 1u)) { }
#endif
                upload(SLOT(first ^ 1u, back), (int)(first ^ 1u));
            }
            flip(SLOT(0, back), SLOT(1, back), 1);
            buf = back;
        } else {
            /* one 240-row picture (the even rows) into the bank not shown;
             * both fields show the same picture */
            const unsigned back = pbank ^ 1u;
            render_pose(&ps, 1, 0);
            flip_wait();
            upload(SLOT(back, 0), 0);
            flip(SLOT(back, 0), SLOT(back, 0), 0);
            pbank = back;
        }
        g_rendered_frames++;
    }
}
#endif /* HOST_TEST */
