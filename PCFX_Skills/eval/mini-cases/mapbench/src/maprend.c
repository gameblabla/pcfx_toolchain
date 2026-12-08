/* maprend.c - see maprend.h.
 *
 * Order: the tiles are walked row by row outwards from the camera's row, and in each row outwards from the camera's column. A tile can only stand in front of
 * tiles that are farther from the camera in both, so this is front to back for every view direction. The camera looks down on everything (it is far above the
 * tallest wall), so whatever is farther away appears higher on the screen: one covered row per column is all the occlusion there is to keep. */
#include "maprend.h"
#include "pfxr.h"                       /* pfxr_sin, pfxr_cos */

/* The drawing is built twice: here with Y8U4V4 words, and by maprend8.c (MR8) with palette indices for a 256-colour BG1 (mr_draw8, mr_clear8). The camera and
 * projection functions are built once, here. */
#ifdef MR8
typedef uint8_t Px;
typedef int8_t PxS;                                          /* (a texel read signed: billboard) */
typedef const uint8_t *Tint;                                 /* a top's tint: the index map of the range colour, 0 none */
#define DRAW_FN(n) n##8
#define TEX(m) ((m)->tex8)
#define SPR_PIX(p) ((p)->pix8)
/* KING shows the high byte of a 256-colour word as the left pixel, and the V810 keeps a halfword's low byte at the even address: in a frame's row, pixel x
 * is the byte x ^ 1 (the upload copies the words as they are) */
#define XO(x) ((x) ^ 1)
static const MrMap *g_m8;                                    /* the map being drawn (its colour tables) */
#else
typedef uint16_t Px;
typedef int16_t PxS;
typedef unsigned Tint;                                       /* the U V a tinted top's texels take, 0 none */
#define DRAW_FN(n) n
#define TEX(m) ((m)->tex)
#define SPR_PIX(p) ((p)->pix)
#define XO(x) (x)
#endif

#define FX 215                          /* the tactics camera's focal lengths in the sheared projection, in pixels: see maprend.h */
#define FY 145
#define NEAR 256                        /* nothing nearer than a tile of depth (the tactics camera) */
#define CUT_NEAR 96                     /* the scripted camera's */
#define SHEAR 3521                      /* tan 54 degrees = 1.376 in Q8 x 10: H = D * SHEAR / 2560 */
#define TOP_ROWS 240
typedef char mr_tex_is_32[MR_TEX == 32 ? 1 : -1];      /* span: a texel column is the top 5 bits of u kept 11 bits up */

static const int32_t ZOOM_D[MR_ZOOMS] = { 1505, 1955, 2560 };        /* Q8 tiles: the desktop's camera at 10, 13 and 17 tiles away */

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int32_t mul14(int32_t a, int32_t b) { return (a * b) >> 14; }
static inline int ceil8(int32_t v) { return (int)((v + 127) >> 8); }                /* the first pixel whose centre is at or past v (Q8) */

/* a ground point in view space: x to the right, z forward (Q8) */
static inline void to_view(const MrCam *c, int32_t x, int32_t z, int32_t *vx, int32_t *vz) {
    const int32_t dx = x - c->cx, dz = z - c->cz;
    *vx = (dx * c->rx_ + dz * c->rz_) >> 14;
    *vz = (dx * c->fx_ + dz * c->fz_) >> 14;
}
static inline int32_t scr_x(const MrCam *c, int32_t vx, int32_t vz) { return 128 * 256 + (vx * (c->fx * 256)) / vz; }       /* Q8 */
static inline int32_t scr_y(const MrCam *c, int32_t h, int32_t vz) { return c->hy + ((c->h - h) * (c->fy * 256)) / vz; }   /* Q8 */

/* how far below the horizon (Q8 rows) a row must be to see floor no farther than MR_FAR */
static int32_t far_below(const MrCam *c) { return (c->h * (c->fy * 256)) / MR_FAR + 1; }
#ifndef MR8
void mr_camera(MrCam *c, int32_t tx, int32_t tz, int yaw, int zoom) {
    const int s = pfxr_sin(yaw & 1023), co = pfxr_cos(yaw & 1023);
    if (zoom < 0) zoom = 0;
    if (zoom >= MR_ZOOMS) zoom = MR_ZOOMS - 1;
    c->tx = tx; c->tz = tz; c->yaw = yaw & 1023; c->zoom = zoom;
    c->fx_ = s; c->fz_ = -co; c->rx_ = co; c->rz_ = s;
    c->d = ZOOM_D[zoom];
    c->h = (c->d * SHEAR) / 2560;
    c->cx = tx - mul14(c->fx_, c->d); c->cz = tz - mul14(c->fz_, c->d);
    c->hy = 120 * 256 - (int32_t)((FY * c->h * 256) / c->d);                         /* the point looked at appears on the middle row */
    c->fx = FX; c->fy = FY; c->near_ = NEAR; c->free_ = 0;
}

static uint32_t isqrt32(uint32_t v) {
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return r;
}

static int64_t along(int a, int32_t dx, int32_t dz) { return (int64_t)pfxr_sin(a & 1023) * dx - (int64_t)pfxr_cos(a & 1023) * dz; }
static int32_t along32(int a, int32_t dx, int32_t dz) { return pfxr_sin(a & 1023) * dx - pfxr_cos(a & 1023) * dz; }
int mr_yaw_of(int32_t dx, int32_t dz) {              /* the step whose (sin, -cos) lies along (dx, dz): every 16th first, then the neighbours of the best */
    int a, best = 0, coarse;
    if (dx > -65536 && dx < 65536 && dz > -65536 && dz < 65536) {    /* (the products fit 32 bits: no 64-bit multiplies; the same steps compared) */
        int32_t bv = along32(0, dx, dz), v;
        for (a = 16; a < 1024; a += 16) if ((v = along32(a, dx, dz)) > bv) { best = a; bv = v; }
        coarse = best;
        for (a = coarse - 15; a < coarse + 16; a++) if ((v = along32(a, dx, dz)) > bv) { best = a & 1023; bv = v; }
        return best;
    }
    for (a = 16; a < 1024; a += 16) if (along(a, dx, dz) > along(best, dx, dz)) best = a;
    coarse = best;
    for (a = coarse - 15; a < coarse + 16; a++) if (along(a, dx, dz) > along(best, dx, dz)) best = a & 1023;
    return best;
}

void mr_look(MrCam *c, int32_t ex, int32_t ey, int32_t ez, int32_t tx, int32_t ty, int32_t tz) {
    const int32_t dx = tx - ex, dz = tz - ez, rise = ey - ty;
    int32_t d = (int32_t)isqrt32((uint32_t)(dx * dx + dz * dz)), d3, cs;
    if (d < 64) d = 64;
    d3 = (int32_t)isqrt32((uint32_t)(d * d + rise * rise));
    if (d3 < d) d3 = d;
    cs = (d << 12) / d3;                              /* the cosine of the pitch, Q12 */
    c->tx = tx; c->tz = tz; c->zoom = MR_ZOOMS - 1;
    c->fx_ = (dx * 16384) / d; c->fz_ = (dz * 16384) / d;
    if (!dx && !dz) c->fz_ = -16384;
    c->rx_ = -c->fz_; c->rz_ = c->fx_;
    c->yaw = mr_yaw_of(c->fx_, c->fz_);
    c->d = d; c->h = ey < 32 ? 32 : ey; c->cx = ex; c->cz = ez;
    c->fx = (MR_CUT_FX * cs) >> 12;
    c->fy = (((MR_CUT_FY * cs) >> 12) * cs) >> 12;
    if (c->fy < 24) c->fy = 24;
    if (c->fx < 64) c->fx = 64;
    c->hy = 120 * 256 - (c->fy * rise * 256) / d;
    c->near_ = CUT_NEAR; c->free_ = 1;
}

int mr_project(const MrCam *c, int32_t x, int32_t z, int32_t h, int *sx, int *sy) {
    int32_t vx, vz;
    to_view(c, x, z, &vx, &vz);
    if (vz < c->near_) return 0;
    *sx = (int)(scr_x(c, vx, vz) >> 8); *sy = (int)(scr_y(c, h, vz) >> 8);
    return 1;
}
int32_t mr_depth(const MrCam *c, int32_t x, int32_t z) {
    int32_t vx, vz;
    to_view(c, x, z, &vx, &vz);
    return vz;
}

int32_t mr_height(const MrMap *m, int32_t x, int32_t z) {
    const int i = (int)(x >> 8), j = (int)(z >> 8);
    if (i < 0 || j < 0 || i >= m->w || j >= m->h) return 0;
    return (int32_t)m->height[j * m->w + i] * 8;
}

int mr_floor_row(const MrCam *c, int row, int32_t *x, int32_t *z, int32_t *dx16, int32_t *dz16) {
    const int32_t below = (row * 256 + 128) - c->hy;                                 /* Q8, positive: under the horizon */
    int32_t dist, sx, sz;
    if (below < far_below(c)) { *x = *z = *dx16 = *dz16 = 0; return 0; }
    dist = (c->h * (c->fy * 256)) / below;
    sx = (c->rx_ * dist) / c->fx; sz = (c->rz_ * dist) / c->fx;                      /* Q14 * Q8 per column */
    *dx16 = sx >> 6; *dz16 = sz >> 6;
    *x = c->cx + mul14(c->fx_, dist) - (int32_t)(((int64_t)sx * 255) >> 15);
    *z = c->cz + mul14(c->fz_, dist) - (int32_t)(((int64_t)sz * 255) >> 15);
    return 1;
}

#endif

#ifdef MR8
void mr_clear8(uint8_t *fb, int16_t (*rx)[2]) {                    /* (extents are even: a pair of bytes at a time) */
    int y;
    for (y = 0; y < MR_H; y++) {
        int n = (rx[y][1] - rx[y][0]) >> 1;
        uint16_t *p = (uint16_t *)(void *)(fb + y * MR_W + rx[y][0]);
        for (; n >= 4; n -= 4, p += 4) { p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 0; }
        for (; n > 0; n--) *p++ = 0;
        rx[y][0] = rx[y][1] = 0;
    }
}
#else
void mr_clear(uint16_t *fb, int16_t (*rx)[2]) {
    int y;
    for (y = 0; y < MR_H; y++) {
        int n = (rx[y][1] - rx[y][0]) >> 1;
        uint32_t *p = (uint32_t *)(fb + y * MR_W + rx[y][0]);
        for (; n >= 4; n -= 4, p += 4) { p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 0; }
        for (; n > 0; n--) *p++ = 0;
        rx[y][0] = rx[y][1] = 0;
    }
}
#endif
static inline void extend(MrState *s, int y, int a, int b) {
    int16_t *r = s->rx[y];
    a &= ~1; b = (b + 1) & ~1;
    if (r[1] <= r[0]) { r[0] = (int16_t)a; r[1] = (int16_t)b; return; }
    if (a < r[0]) r[0] = (int16_t)a;
    if (b > r[1]) r[1] = (int16_t)b;
}
#ifdef MR_SEEN
static inline void seen(MrState *s) { if (s->seen) s->seen[s->cur_item >> 3] |= (uint8_t)(1 << (s->cur_item & 7)); }
#else
#define seen(s) ((void)0)
#endif

/* the rows [y0, y1) were written between the columns x0 and x1 - 1 (walls and billboards report their whole box once: cheaper than per column, a little wide) */
static void extend_box(MrState *s, int x0, int x1, int y0, int y1) {
    int y;
    if (x0 >= x1) return;
    for (y = y0; y < y1; y++) extend(s, y, x0, x1);
}

/* ---------------------------------------------------------------------------------------------------------------------------------------------------- walls */
/* the face of a tile from (ax, az) to (bx, bz), left to right as seen from outside, between heights lo and hi */
static void wall(MrState *s, Px *fb, const MrCam *c, int32_t ax, int32_t az, int32_t bx, int32_t bz, int32_t lo, int32_t hi, const Px *tex) {
    int32_t vx0, vz0, vx1, vz1, u0 = 0, u1 = MR_TEX * 256, sx0, sx1, iz0, iz1, uz0, uz1, w, diz, duz, iz, uz, kt, kb;
    int x, xa, xb, left = MR_W, right = 0, upper = MR_H, lower = 0;
    to_view(c, ax, az, &vx0, &vz0); to_view(c, bx, bz, &vx1, &vz1);
    {
        const int32_t nr = c->near_;
        if (vz0 < nr && vz1 < nr) return;
        if (vz0 < nr) { const int32_t t = ((nr - vz0) << 8) / (vz1 - vz0); vx0 += ((vx1 - vx0) * t) >> 8; u0 = (MR_TEX * t); vz0 = nr; }
        else if (vz1 < nr) { const int32_t t = ((nr - vz1) << 8) / (vz0 - vz1); vx1 += ((vx0 - vx1) * t) >> 8; u1 = MR_TEX * 256 - MR_TEX * t; vz1 = nr; }
    }
    sx0 = scr_x(c, vx0, vz0); sx1 = scr_x(c, vx1, vz1);
    if (sx1 <= sx0) return;
    xa = imax(ceil8(sx0), s->L[0]); xb = imin(ceil8(sx1), s->L[1]);
    if (xa >= xb) return;
    iz0 = (1 << 28) / vz0; iz1 = (1 << 28) / vz1;                      /* 1 / z and u / z are linear across the screen */
    uz0 = (int32_t)(((int64_t)u0 * iz0) >> 12); uz1 = (int32_t)(((int64_t)u1 * iz1) >> 12);
    w = sx1 - sx0;
    diz = ((iz1 - iz0) * 256) / w; duz = ((uz1 - uz0) * 256) / w;
    iz = iz0 + (int32_t)(((int64_t)diz * (xa * 256 + 128 - sx0)) >> 8);
    uz = uz0 + (int32_t)(((int64_t)duz * (xa * 256 + 128 - sx0)) >> 8);
    kt = (c->h - hi) * c->fy; kb = (c->h - lo) * c->fy;
    for (x = xa; x < xb; x++, iz += diz, uz += duz) {
        const int32_t yt = c->hy + (int32_t)(((int64_t)kt * iz) >> 20);              /* Q8 */
        int top = imax(ceil8(yt), s->L[2]), bot;
        const int cl = s->clip[x];
        if (top >= cl) continue;
        bot = imin(ceil8(c->hy + (int32_t)(((int64_t)kb * iz) >> 20)), cl);
        if (top < bot) {
            const int32_t z = (1 << 28) / iz;
            const int32_t dv = (z * (MR_TEX * 256)) / c->fy;                         /* texels per row, Q16 */
            const Px *col = tex + ((((uz << 4) / (iz >> 8 ? iz >> 8 : 1)) >> 8) & (MR_TEX - 1));   /* u = (u / z) / (1 / z), Q8 */
            int32_t v = (int32_t)(((int64_t)(top * 256 + 128 - yt) * dv) >> 8);
            Px *p = fb + top * MR_W + XO(x);
            int n = bot - top;
            if (v < 0) v = 0;
            do { *p = col[(v >> 11) & ((MR_TEX - 1) << 5)]; p += MR_W; v += dv; } while (--n);
            seen(s);
            if (x < left) left = x;
            right = x + 1;
            if (top < upper) upper = top;
            if (bot > lower) lower = bot;
        }
        s->clip[x] = (uint8_t)top;
    }
    extend_box(s, left, right, upper, lower);
}

/* ------------------------------------------------------------------------------------------------------------------------------------------------ the tops */
static int level_of(MrState *s, int32_t h) {
    int i;
    for (i = 0; i < s->nlevels; i++) if (s->level_h[i] == h) return i;
    if (s->nlevels < MR_LEVELS) { s->level_h[s->nlevels] = h; return s->nlevels++; }
    s->level_h[MR_LEVELS - 1] = h;                                                   /* more heights than levels: the last one is recomputed */
    { int y; for (y = 0; y < MR_H; y++) s->row[MR_LEVELS - 1][y].stamp = 0; }
    return MR_LEVELS - 1;
}
/* a row's texture coordinates at height level lv: once per picture (out of line: span's own loop stays small in the 1 KB instruction cache) */
#define NOINLINE __attribute__((noinline))
void DRAW_FN(mr_span_row)(MrState *s, const MrCam *c, int lv, int y);      /* (not static: asm/mr_span8.S calls it) */
#define span_row DRAW_FN(mr_span_row)
NOINLINE void span_row(MrState *s, const MrCam *c, int lv, int y) {
    const int32_t below = (y * 256 + 128) - c->hy > 64 ? (y * 256 + 128) - c->hy : 64;
    const int32_t dist = ((c->h - s->level_h[lv]) * (c->fy * 256)) / below;
    const int32_t du = (c->rx_ * dist) / (2 * c->fx), dv = (c->rz_ * dist) / (2 * c->fx);       /* texels (32 a tile) per column, Q16 */
    s->row[lv][y].du = du; s->row[lv][y].dv = dv;
    s->row[lv][y].u = (int32_t)((uint32_t)(c->cx + mul14(c->fx_, dist)) << 13) - ((du * 255) >> 1);
    s->row[lv][y].v = (int32_t)((uint32_t)(c->cz + mul14(c->fz_, dist)) << 13) - ((dv * 255) >> 1);
    s->row[lv][y].stamp = s->stamp;
}
/* what the spans of one top share (top() fills it once; asm/mr_span8.S reads it at these offsets). clip, starts and ytop: for the column loop in assembly */
typedef struct { MrState *s; Px *fb; const MrCam *c; int lv; const Px *tex; Tint tint; void *rows; int16_t *rx; uint32_t stamp;
                 uint8_t *clip; uint16_t *starts; int32_t ytop; } SpanCtx;
#if defined(PFXR_ASM)
typedef char span_ctx_layout[sizeof(void *) == 4 && sizeof(SpanCtx) == 48 && sizeof(((MrState *)0)->row[0][0]) == 20 ? 1 : -1];
void mr_span8_v810(const SpanCtx *k, int y, int x0, int x1);                   /* span() untinted, pixel for pixel (asm/mr_span8.S; 64K colours: mr_span16) */
void mr_span16_v810(const SpanCtx *k, int y, int x0, int x1);
void mr_top_spans8_v810(const SpanCtx *k, int xa, int xb, const int32_t *lo);   /* top()'s columns to spans untinted (hi[x] is lo[x + MR_W]) */
void mr_top_spans16_v810(const SpanCtx *k, int xa, int xb, const int32_t *lo);
#ifdef MR8
#define TOP_SPANS_V810 mr_top_spans8_v810
#else
#define TOP_SPANS_V810 mr_top_spans16_v810
#endif
#endif
/* One accumulator steps u and v (P += D, as asm/mr_span8.S): u's 5 texel bits and 11 of fraction in the upper half, v's in the lower; v's carry out of its
 * texel bits lands in u's last bit of fraction, and the steps are rounded to 11 bits (a span of 32 pixels may end ~1/128 texel off) */
#define TEXEL_P(p) (tex + (((p) & 0xF800u) >> 6) + ((p) >> 27))
static uint32_t span_p(int32_t u, int32_t v) { return (((uint32_t)u << 11) & 0xFFFF0000u) | (((uint32_t)v >> 5) & 0xFFFFu); }
static uint32_t span_d(int32_t du, int32_t dv) { return ((((uint32_t)du << 11) + 0x8000u) & 0xFFFF0000u) + (uint32_t)((dv + 16) >> 5); }
#ifdef MR8
static NOINLINE void span8_tint(uint8_t *q, int x, int x1, uint32_t p, uint32_t d, const uint8_t *tex, const uint8_t *tint) {
    for (; x < x1; x++) { q[x ^ 1] = tint[*TEXEL_P(p)]; p += d; }
}
#endif
/* the texels of [x0, x1) of row y. u and v in one accumulator (span_p, above; asm/mr_span8.S the same, pixel for pixel: one add a pixel instead of two,
 * 5% off the span's time). 256 colours: pixel x is byte x ^ 1 (XO), and four pixels make one word store; 64K colours: two. A texel load and a frame store lie in different 2 KB DRAM pages, so byte by
 * byte every pixel paid two page changes; now four loads in a row (the second and later ones cheaper) and one store. */
#if defined(PFXR_ASM) && !defined(MR_SPAN_C)
#define SPAN_UNTINTED 0                 /* (top() gives the untinted spans to the assembly: only tinted ones come here) */
#else
#define SPAN_UNTINTED 1
#endif
static NOINLINE void span(const SpanCtx *k, int y, int x0, int x1) {
    MrState *const s = k->s;
    int32_t u, v, du, dv;
    if (s->row[k->lv][y].stamp != s->stamp) span_row(s, k->c, k->lv, y);
    du = s->row[k->lv][y].du; dv = s->row[k->lv][y].dv;
    u = s->row[k->lv][y].u + du * x0; v = s->row[k->lv][y].v + dv * x0;
    extend(s, y, x0, x1);
    seen(s);
    {
        const Px *const tex = k->tex;
        uint32_t p = span_p(u, v);
        const uint32_t d = span_d(du, dv);
        int x = x0;
#ifdef MR8
        uint8_t *const q = k->fb + y * MR_W;
        if (k->tint || !SPAN_UNTINTED) { span8_tint(q, x0, x1, p, d, tex, k->tint); return; }
        for (; x & 3 && x < x1; x++) { q[x ^ 1] = *TEXEL_P(p); p += d; }
        for (; x + 4 <= x1; x += 4) {
            const uint32_t ta = *TEXEL_P(p), tb = *TEXEL_P(p + d), tc = *TEXEL_P(p + 2 * d), td = *TEXEL_P(p + 3 * d);
            *(uint32_t *)(void *)(q + x) = tb | ta << 8 | td << 16 | tc << 24;
            p += 4 * d;
        }
        for (; x < x1; x++) { q[x ^ 1] = *TEXEL_P(p); p += d; }
#else
        uint16_t *const q = k->fb + y * MR_W;
        const Tint tint = k->tint;
        if (tint || !SPAN_UNTINTED) { for (; x < x1; x++) { q[x] = (uint16_t)((*TEXEL_P(p) & 0xFF00u) | tint); p += d; } return; }
        if (x & 1 && x < x1) { q[x++] = *TEXEL_P(p); p += d; }
        for (; x + 2 <= x1; x += 2) {          /* two pixels a word store (a texel and the frame are different DRAM pages) */
            const uint32_t ta = *TEXEL_P(p), tb = *TEXEL_P(p + d);
            *(uint32_t *)(void *)(q + x) = ta | tb << 16;
            p += 2 * d;
        }
        if (x < x1) q[x] = *TEXEL_P(p);
#endif
    }
#undef TEXEL_P
}

typedef struct { int32_t x, z; } V2;
/* the corners of a level rectangle on the screen, cut at the near plane; returns the count */
static int outline_of(const MrCam *c, int32_t x0, int32_t z0, int32_t x1, int32_t z1, int32_t h, int32_t *sx, int32_t *sy) {
    V2 in[4], out[6];
    int i, n = 0;
    to_view(c, x0, z0, &in[0].x, &in[0].z); to_view(c, x1, z0, &in[1].x, &in[1].z);
    to_view(c, x1, z1, &in[2].x, &in[2].z); to_view(c, x0, z1, &in[3].x, &in[3].z);
    for (i = 0; i < 4; i++) {
        const V2 a = in[i], b = in[(i + 1) & 3];
        if (a.z >= c->near_) out[n++] = a;
        if ((a.z >= c->near_) != (b.z >= c->near_)) {
            const int32_t t = ((c->near_ - a.z) * 256) / (b.z - a.z);
            out[n].x = a.x + (((b.x - a.x) * t) >> 8); out[n].z = c->near_; n++;
        }
    }
    for (i = 0; i < n; i++) { sx[i] = scr_x(c, out[i].x, out[i].z); sy[i] = scr_y(c, h, out[i].z); }
    return n;
}
/* top()'s columns the long way: the smallest and largest row of every edge over each column (out of line: it has never been needed) */
static NOINLINE void top_minmax(const int32_t *sx, const int32_t *sy, int n, int xa, int xb, int32_t *lo, int32_t *hi) {
    int k, x;
    for (x = xa; x < xb; x++) { lo[x] = 1 << 30; hi[x] = -(1 << 30); }
    for (k = 0; k < n; k++) {
        int32_t ax = sx[k], ay = sy[k], bx = sx[k + 1 < n ? k + 1 : 0], by = sy[k + 1 < n ? k + 1 : 0], y, step;
        int a, b;
        if (ax == bx) continue;
        if (ax > bx) { const int32_t tx = ax, ty = ay; ax = bx; ay = by; bx = tx; by = ty; }
        a = imax(ceil8(ax), xa); b = imin(ceil8(bx), xb);
        if (a >= b) continue;
        step = (((by - ay) * 2048) / (bx - ax)) * 32;
        y = (int32_t)((int64_t)ay * 256 + (((int64_t)step * (a * 256 + 128 - ax)) >> 8));
        for (x = a; x < b; x++, y += step) { const int32_t y8 = y >> 8; if (y8 < lo[x]) lo[x] = y8; if (y8 > hi[x]) hi[x] = y8; }
    }
}
static NOINLINE void top(MrState *s, Px *fb, const MrCam *c, int i, int j, int32_t h, const Px *tex, Tint tint) {
    static int32_t lohi[2][MR_W];
    int32_t *const lo = lohi[0], *const hi = lohi[1];
    int32_t sx[6], sy[6], minx = 1 << 30, maxx = -(1 << 30), *e;
    const int n = outline_of(c, i * 256, j * 256, i * 256 + 256, j * 256 + 256, h, sx, sy);
    int k, x, xa, xb, lv, pt = MR_H, pb = -1, cov[2] = { 0, 0 };
    SpanCtx sk;
    if (n < 3) return;
    for (k = 0; k < n; k++) { if (sx[k] < minx) minx = sx[k]; if (sx[k] > maxx) maxx = sx[k]; }
    xa = imax(ceil8(minx), s->L[0]); xb = imin(ceil8(maxx), s->L[1]);
    if (xa >= xb) return;
    /* The outline is convex: the edges that go right (in its order) are one chain from its leftmost corner to its rightmost, those that go left the other,
     * and each chain's edges cover every column of [xa, xb) once. So an edge writes its chain's row of each column (lo or hi) without a compare, and the
     * spans below take the smaller as the top: the rows the old min / max over all edges gave. Should rounding ever make a chain fold back (its columns not
     * covered exactly once), the min / max walk is done instead. */
    for (k = 0; k < n; k++) {
        int32_t ax = sx[k], ay = sy[k], bx = sx[k + 1 < n ? k + 1 : 0], by = sy[k + 1 < n ? k + 1 : 0], y, step;
        int a, b;
        if (ax == bx) continue;
        e = lo;
        if (ax > bx) { const int32_t tx = ax, ty = ay; ax = bx; ay = by; bx = tx; by = ty; e = hi; }
        a = imax(ceil8(ax), xa); b = imin(ceil8(bx), xb);
        if (a >= b) continue;
        cov[e == hi] += b - a;
        step = (((by - ay) * 2048) / (bx - ax)) * 32;                                  /* Q16 rows per column (a corner is never 2000 rows away) */
        y = (int32_t)((int64_t)ay * 256 + (((int64_t)step * (a * 256 + 128 - ax)) >> 8));     /* Q16 */
        for (x = a; x < b; x++, y += step) e[x] = y >> 8;
    }
    if (cov[0] != xb - xa || cov[1] != xb - xa) top_minmax(sx, sy, n, xa, xb, lo, hi);
    lv = level_of(s, h);
    sk.s = s; sk.fb = fb; sk.c = c; sk.lv = lv; sk.tex = tex; sk.tint = tint; sk.rows = s->row[lv]; sk.rx = s->rx[0]; sk.stamp = s->stamp;
#if defined(PFXR_ASM) && !defined(MR_SPAN_C)          /* (MR_SPAN_C: the C spans, a reference build) */
    if (!tint) { sk.clip = s->clip; sk.starts = s->span_start; sk.ytop = s->L[2]; TOP_SPANS_V810(&sk, xa, xb, lo); return; }   /* (the loop below, in 1 KB of cache beside the span) */
#endif
    /* columns to spans (Doom's R_MakeSpans): rows t .. b inclusive of each column; a row's span starts where the row appears and is drawn where it ends */
    for (x = xa; x <= xb; x++) {
        int t = MR_H, b = -1;
        int32_t l, r;
        if (x < xb && (l = lo[x], r = hi[x], l > r ? (l = r, r = lo[x]) : 0, r >= l)) {
            const int cl = s->clip[x];
            int t0 = imax(ceil8(l), s->L[2]), b0 = imin(ceil8(r), cl);
            if (cl - b0 == 1) b0 = cl;                                               /* the seam against the face below, off by a row's rounding */
            if (t0 < b0) { t = t0; b = b0 - 1; s->clip[x] = (uint8_t)t0; }
        }
        {
            int t1 = pt, b1 = pb, t2 = t, b2 = b;
            while (t1 < t2 && t1 <= b1) { span(&sk, t1, s->span_start[t1], x); t1++; }
            while (b1 > b2 && b1 >= t1) { span(&sk, b1, s->span_start[b1], x); b1--; }
            while (t2 < t1 && t2 <= b2) { s->span_start[t2] = (uint16_t)x; t2++; }
            while (b2 > b1 && b2 >= t2) { s->span_start[b2] = (uint16_t)x; b2--; }
        }
        pt = t; pb = b;
    }
}

/* the frame round the cursor's tile, on its top, over what was drawn before it (clip: the column limits from before the tile's own top) */
static void line(MrState *s, Px *fb, int32_t x0, int32_t y0, int32_t x1, int32_t y1, const uint8_t *clip, Px col) {
    int32_t dx = x1 - x0, dy = y1 - y0, n = imax(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) >> 8, k;
    if (n < 1) n = 1;
    if (n > 600) return;
    dx /= n; dy /= n;
    for (k = 0; k <= n; k++, x0 += dx, y0 += dy) {
        const int x = (int)(x0 >> 8), y = (int)(y0 >> 8);
        int t;
        for (t = 0; t < 2; t++)
            if (x >= 0 && x < MR_W && y + t >= s->L[2] && y + t < clip[x]) { fb[(y + t) * MR_W + XO(x)] = col; extend(s, y + t, x, x + 1); }
    }
}
static NOINLINE void cursor(MrState *s, Px *fb, const MrCam *c, int i, int j, int32_t h, const uint8_t *clip, Px col) {
    int32_t sx[6], sy[6];
    const int n = outline_of(c, i * 256 + 16, j * 256 + 16, i * 256 + 240, j * 256 + 240, h, sx, sy);
    int k;
    for (k = 0; k < n; k++) line(s, fb, sx[k], sy[k], sx[(k + 1) % n], sy[(k + 1) % n], clip, col);
}

/* ---------------------------------------------------------------------------------------------------------------------------------------------- billboards */
/* a billboard's place on the screen: its foot point, and (when it has a sprite) the sprite's rectangle cut to [L), the steps through the sprite and where they
 * start. 0: not drawn (behind the near plane, too small) */
typedef struct { int sx, sy, x0, x1, y0, y1; int32_t du, dv, u0, v0; } BillAt;
static int bill_at(const MrCam *c, const MrBill *b, int32_t h, const int16_t *L, BillAt *o) {
    int32_t vx, vz, sx, sy;
    const MrSprite *p = b->spr;
    to_view(c, b->x, b->z, &vx, &vz);
    /* (a scripted camera does not draw scenery right in front of its eye: one tree would be the whole picture) */
    if (vz < (c->free_ && !(b->flags & MR_BB_ASPECT) ? 2 * c->near_ + 64 : c->near_)) return 0;
    sx = scr_x(c, vx, vz); sy = scr_y(c, h, vz);
    o->sx = (int)(sx >> 8); o->sy = (int)(sy >> 8);
    if (p) {
        const int32_t sc = (c->fx << 22) / ((vz * p->ppt) >> 2);                    /* screen pixels per sprite pixel, Q16 */
        const int32_t scv = (b->flags & MR_BB_ASPECT) ? sc : sc + (sc >> 2);       /* a billboard faces the camera: no foreshortening, only the pixels' 5:4 */
        const int32_t left = sx - (int32_t)(((int64_t)p->ax * sc) >> 8), upper = sy - (int32_t)(((int64_t)p->ay * scv) >> 8);   /* Q8 */
        const int32_t right = left + (int32_t)(((int64_t)p->w * sc) >> 8), lower = upper + (int32_t)(((int64_t)p->h * scv) >> 8);
        if (sc < 4096 || scv < 4096) return 0;
        o->x0 = imax(ceil8(left), L[0]); o->x1 = imin(ceil8(right), L[1]); o->y0 = imax(ceil8(upper), L[2]); o->y1 = imin(ceil8(lower), L[3]);
        o->du = (int32_t)((1u << 31) / (uint32_t)(sc >> 1));
        o->dv = scv == sc ? o->du : (int32_t)((1u << 31) / (uint32_t)(scv >> 1));
        o->u0 = (int32_t)(((int64_t)(o->x0 * 256 + 128 - left) * o->du) >> 8);
        o->v0 = (int32_t)(((int64_t)(o->y0 * 256 + 128 - upper) * o->dv) >> 8);
    } else o->x0 = o->x1 = o->y0 = o->y1 = 0;
    return 1;
}
#ifndef MR8
int mr_bill_box(const MrMap *m, const MrCam *c, const MrBill *b, int16_t box[4]) {
    static const int16_t ALL[4] = { 0, MR_W, 0, MR_H };
    BillAt a;
    int x0, x1, y0, y1;
    if (!bill_at(c, b, mr_height(m, b->x, b->z), ALL, &a)) return 0;
    x0 = a.x0; x1 = a.x1; y0 = a.y0; y1 = a.y1;
    if (x1 <= x0 || y1 <= y0) { x0 = MR_W; x1 = 0; y0 = MR_H; y1 = 0; }
    if (b->bar) {                                          /* (billboard: the rim's columns and rows) */
        x0 = imin(x0, a.sx - MR_BAR / 2 - 1); x1 = imax(x1, a.sx + MR_BAR / 2 + 1);
        y0 = imin(y0, a.sy + 1); y1 = imax(y1, a.sy + 5);
    }
    x0 = imax(x0, 0); x1 = imin(x1, MR_W); y0 = imax(y0, 0); y1 = imin(y1, MR_H);
    if (x1 <= x0 || y1 <= y0) return 0;
    box[0] = (int16_t)x0; box[1] = (int16_t)x1; box[2] = (int16_t)y0; box[3] = (int16_t)y1;
    return 1;
}
#endif
/* what a billboard may cover is what is still uncovered when the walk reaches its tile */
static NOINLINE void queue(MrState *s, const MrCam *c, const MrBill *b, int index, int32_t h) {
    MrDraw *d;
    BillAt at;
    int n, x;
    if (s->ndraw >= MR_MAXBB || !bill_at(c, b, h, s->L, &at)) return;
    d = &s->draw[s->ndraw];
    d->bill = (uint16_t)index; d->bx = (int16_t)at.sx; d->by = (int16_t)at.sy;
    d->du = at.du; d->dv = at.dv; d->u0 = at.u0; d->v0 = at.v0;
    {   /* the columns whose clip rows are kept: the sprite's and the health bar's */
        int a = at.x0, e = at.x1;
        if (b->bar) { const int l = imax(d->bx - MR_BAR / 2 - 1, s->L[0]), r = imin(d->bx + MR_BAR / 2 + 1, s->L[1]); if (l < r) { if (a >= e) { a = l; e = r; } else { a = imin(a, l); e = imax(e, r); } } }
        if (a >= e) return;
        n = e - a;
        if (s->npool + n + 2 > MR_POOL) return;
        d->clip = (uint16_t)s->npool;
        s->pool[s->npool++] = (uint8_t)a; s->pool[s->npool++] = (uint8_t)(e - 1);
        for (x = a; x < e; x++) s->pool[s->npool++] = s->clip[x];
    }
    d->x0 = (int16_t)at.x0; d->x1 = (int16_t)at.x1; d->y0 = (int16_t)at.y0; d->y1 = (int16_t)at.y1;
    s->ndraw++;
}
static void billboard(MrState *s, Px *fb, const MrBill *b, const MrDraw *d) {
    const MrSprite *p = b->spr;
    const uint8_t *k = s->pool + d->clip;
    const int a = k[0], e = k[1] + 1;
    const uint8_t *clip = k + 2 - a;                       /* clip[x] for x in a .. e - 1 */
    int x;
    if (p) {
        /* Most of a cutscene's drawing is this loop, so nothing is worked out per pixel that can be worked out once: the source row of each screen row is the
         * same in every column, and the sprite's fields are kept in registers (a store to fb would make the compiler read them again) */
        static int32_t source[MR_H];                       /* per screen row from d->y0: its source row, as a byte offset into the sprite */
        const Px *const pix = SPR_PIX(p);
        const int pw = p->w, ph = p->h, y0 = d->y0, flip = b->flags & MR_BB_FLIP;
#ifdef MR8
        const uint8_t *const grey = (b->flags & MR_BB_GREY) ? g_m8->grey8 : 0;
#else
        const int grey = b->flags & MR_BB_GREY;
#endif
        const int32_t du = d->du;
        int32_t u = d->u0, v = d->v0;
        int left = MR_W, right = 0, upper = MR_H, lower = 0, y;
        for (y = y0; y < d->y1; y++, v += d->dv) {
            int iy = (int)(v >> 16);
            if (iy >= ph) iy = ph - 1;
            source[y - y0] = iy * pw * (int32_t)sizeof(Px);
        }
        for (x = d->x0; x < d->x1; x++, u += du) {
            const int n = imin(d->y1, clip[x]) - y0;
            int ix = (int)(u >> 16), first = 0, k, last;
            const uint8_t *col;
            const int32_t *from, *end;
            Px *q, *drawn;
            if (n <= 0) continue;
            if (ix >= pw) ix = pw - 1;
            if (ix < 0) ix = 0;
            col = (const uint8_t *)(pix + (flip ? pw - 1 - ix : ix));
            /* (a texel is read as a signed value: no zero-extension a pixel, and it is non-zero just the same) */
#define TEXEL_AT(o) (*(const PxS *)(const void *)(col + (o)))
            while (first < n && !TEXEL_AT(source[first])) first++;                 /* clear above the figure */
            if (first == n) continue;
            q = drawn = fb + (y0 + first) * MR_W + XO(x);
            from = source + first; end = source + n;
#ifdef MR8
            if (grey) { for (; from < end; from++, q += MR_W) { const int t = TEXEL_AT(*from); if (t) { *q = grey[(uint8_t)t]; drawn = q; } } }
#else
            if (grey) { for (; from < end; from++, q += MR_W) { const int t = TEXEL_AT(*from); if (t) { *q = (uint16_t)((t & 0xFF00) | 0x88); drawn = q; } } }
#endif
            else for (; from < end; from++, q += MR_W) { const int t = TEXEL_AT(*from); if (t) { *q = (Px)t; drawn = q; } }
#undef TEXEL_AT
            k = y0 + first;
            last = (int)((drawn - fb) >> 8);                                       /* MR_W is 256 */
            seen(s);
            if (x < left) left = x;
            right = x + 1;
            if (k < upper) upper = k;
            if (last >= lower) lower = last + 1;
        }
        extend_box(s, left, right, upper, lower);
    }
    if (b->bar) {                                          /* the health bar: a dark rim, the filled part in the team's colour */
        const int left = d->bx - MR_BAR / 2, fill = b->bar - 1;
        int y;
        for (x = imax(left - 1, a); x < imin(left + MR_BAR + 1, e); x++)
            for (y = d->by + 1; y < d->by + 5; y++) {
                if (y < s->L[2] || y >= imin(clip[x], MR_H)) continue;
#ifdef MR8
                fb[y * MR_W + XO(x)] = y == d->by + 1 || y == d->by + 4 || x < left || x >= left + MR_BAR ? g_m8->rim8 : x - left < fill ? (Px)b->bar_col : g_m8->empty8;
#else
                fb[y * MR_W + x] = (uint16_t)(y == d->by + 1 || y == d->by + 4 || x < left || x >= left + MR_BAR ? 0x1088u : x - left < fill ? b->bar_col : 0x4088u);
#endif
                extend(s, y, x, x + 1);
            }
    }
}

/* ------------------------------------------------------------------------------------------------------------------------------------------------ the walk */
static inline int visible(const uint8_t *vis, int item) { return !vis || (vis[item >> 3] >> (item & 7)) & 1; }

/* a picture drawn in part: a tile wholly outside the rectangle changes nothing in it (out of line, as everything tile does not do for most tiles: tile's
 * own code then stays within the 1 KB instruction cache) */
static NOINLINE int outside_lim(const MrState *s, const MrCam *c, int i, int j, int32_t h) {
    int32_t x0 = 1 << 30, x1 = -(1 << 30), y0 = 1 << 30, y1 = -(1 << 30);
    int q;
    for (q = 0; q < 4; q++) {
        int32_t cx, cz;
        to_view(c, (i + (q & 1)) * 256, (j + (q >> 1)) * 256, &cx, &cz);
        if (cz < c->near_) return 0;
        cx = scr_x(c, cx, cz); if (cx < x0) x0 = cx; if (cx > x1) x1 = cx;      /* (walls are upright: a column is the same at every height) */
        { const int32_t yt = scr_y(c, h, cz), yb = scr_y(c, 0, cz); if (yt < y0) y0 = yt; if (yb > y1) y1 = yb; }
    }
    return ceil8(x1) < s->L[0] || ceil8(x0) > s->L[1] || ceil8(y1) < s->L[2] || ceil8(y0) > s->L[3];
}

/* the faces of tile (i, j) the camera is outside of, where the neighbour is lower: west and south take the light, north and east are shaded (the next texture) */
static NOINLINE void walls(MrState *s, Px *fb, const MrMap *m, const MrCam *c, int i, int j, int32_t h) {
    const int t = j * m->w + i;
    const Px *wt = TEX(m) + (uint32_t)m->wall[t] * MR_TEX * MR_TEX;
    const int32_t x0 = i * 256, x1 = x0 + 256, z0 = j * 256, z1 = z0 + 256;
    int32_t n;
    if (c->cx < x0) { n = i > 0 ? m->height[t - 1] * 8 : 0; if (n < h) wall(s, fb, c, x0, z0, x0, z1, n, h, wt); }
    if (c->cx > x1) { n = i + 1 < m->w ? m->height[t + 1] * 8 : 0; if (n < h) wall(s, fb, c, x1, z1, x1, z0, n, h, wt + MR_TEX * MR_TEX); }
    if (c->cz < z0) { n = j > 0 ? m->height[t - m->w] * 8 : 0; if (n < h) wall(s, fb, c, x1, z0, x0, z0, n, h, wt + MR_TEX * MR_TEX); }
    if (c->cz > z1) { n = j + 1 < m->h ? m->height[t + m->w] * 8 : 0; if (n < h) wall(s, fb, c, x0, z1, x1, z1, n, h, wt); }
}

static void tile(MrState *s, Px *fb, const MrMap *m, const MrCam *c, const MrBill *bb, int i, int j, int ci, int cj, uint16_t ccol, const uint8_t *vis) {
    const int t = j * m->w + i, item = j * MR_MAXW + i;
    const int32_t h = (int32_t)m->height[t] * 8;
    const int is_cursor = i == ci && j == cj;
    int k = s->head[item];
    int32_t vx, vz;
    if (!h && k < 0 && !is_cursor) return;
    to_view(c, i * 256 + 128, j * 256 + 128, &vx, &vz);                                /* the whole tile outside the view: nothing to do */
    if (vz < -256) return;
    if (vz > 512 && (vx - 256) * c->fx > (vz + 192) * 128) return;
    if (vz > 512 && (-vx - 256) * c->fx > (vz + 192) * 128) return;
    for (; k >= 0; k = s->next[k]) if (visible(vis, MR_MAXW * MR_MAXH + k)) queue(s, c, &bb[k], k, mr_height(m, bb[k].x, bb[k].z));
    if ((s->L[1] - s->L[0] < MR_W || s->L[3] - s->L[2] < TOP_ROWS) && !is_cursor && outside_lim(s, c, i, j, h)) return;
    if (h && visible(vis, item)) { s->cur_item = item; walls(s, fb, m, c, i, j, h); }
    {
        static uint8_t before[MR_W];
        if (is_cursor) { int x; for (x = 0; x < MR_W; x++) before[x] = s->clip[x]; }
        if (h && h < c->h && visible(vis, item)) {                /* (a top above the eye shows nothing) */
            const int tint = m->tint ? m->tint[t] : 0;
            s->cur_item = item;
#ifdef MR8
            top(s, fb, c, i, j, h, TEX(m) + (uint32_t)m->top[t] * MR_TEX * MR_TEX, tint == 1 || tint == 2 ? m->tint8[tint] : 0);
#else
            top(s, fb, c, i, j, h, TEX(m) + (uint32_t)m->top[t] * MR_TEX * MR_TEX, tint == 1 ? 0xC6u : tint == 2 ? 0x6Cu : 0u);
#endif
        }
        if (is_cursor) cursor(s, fb, c, i, j, h, before, (Px)ccol);
    }
}

void DRAW_FN(mr_draw)(MrState *s, Px *fb, const MrMap *m, const MrCam *c, const MrBill *bb, int nbb, int ci, int cj, uint16_t ccol, const uint8_t *vis) {
    int i, j, k, oi, oj, x0, x1, z0, z1, di, dj;
    int32_t bx0 = 1 << 30, bx1 = -(1 << 30), bz0 = 1 << 30, bz1 = -(1 << 30);
#ifdef MR8
    g_m8 = m;
#endif
    if (s->lim[1] > s->lim[0]) for (i = 0; i < 4; i++) s->L[i] = s->lim[i];
    else { s->L[0] = 0; s->L[1] = MR_W; s->L[2] = 0; s->L[3] = TOP_ROWS; }
    for (i = 0; i < MR_W; i++) s->clip[i] = (uint8_t)(i >= s->L[0] && i < s->L[1] ? s->L[3] : 0);
    s->ndraw = 0; s->npool = 0; s->nlevels = 0; s->stamp++;
    if (nbb > MR_MAXBB) nbb = MR_MAXBB;
    for (i = 0; i < MR_MAXW * MR_MAXH; i++) s->head[i] = -1;
    for (k = nbb - 1; k >= 0; k--) {
        const int bi = (int)(bb[k].x >> 8), bj = (int)(bb[k].z >> 8);
        if (bi < 0 || bj < 0 || bi >= m->w || bj >= m->h) continue;
        s->next[k] = s->head[bj * MR_MAXW + bi]; s->head[bj * MR_MAXW + bi] = (int16_t)k;
    }
    /* the tiles that can be in the picture: the box of the view's ground footprint, from the bottom row to the top one, with room for what stands up */
    for (k = 0; k < 2; k++) {
        int32_t below = (k ? 128 : (MR_H + 64) * 256) - c->hy, dist, half;
        if (c->free_ && below < far_below(c)) below = far_below(c);   /* the horizon is in the picture: as far as the floor goes */
        dist = (c->h * (c->fy * 256)) / below; half = (dist * 140) / c->fx;
        int side;
        for (side = -1; side <= 1; side += 2) {
            const int32_t x = c->cx + mul14(c->fx_, dist) + side * mul14(c->rx_, half), z = c->cz + mul14(c->fz_, dist) + side * mul14(c->rz_, half);
            bx0 = x < bx0 ? x : bx0; bx1 = x > bx1 ? x : bx1;
            bz0 = z < bz0 ? z : bz0; bz1 = z > bz1 ? z : bz1;
        }
    }
    x0 = imax((int)(bx0 >> 8) - 1, 0); x1 = imin((int)(bx1 >> 8) + 2, m->w);
    z0 = imax((int)(bz0 >> 8) - 1, 0); z1 = imin((int)(bz1 >> 8) + 2, m->h);
    if (x0 < x1 && z0 < z1) {
        oi = imin(imax((int)(c->cx >> 8), x0), x1 - 1); oj = imin(imax((int)(c->cz >> 8), z0), z1 - 1);
        for (dj = 0; oj + dj < z1 || oj - dj >= z0; dj++) {
            int side;
            for (side = 0; side < (dj ? 2 : 1); side++) {
                j = side ? oj - dj : oj + dj;
                if (j < z0 || j >= z1) continue;
                for (di = 0; oi + di < x1 || oi - di >= x0; di++) {
                    if (oi + di < x1) tile(s, fb, m, c, bb, oi + di, j, ci, cj, ccol, vis);
                    if (di && oi - di >= x0) tile(s, fb, m, c, bb, oi - di, j, ci, cj, ccol, vis);
                }
            }
            if (s->yield) { s->yield(); if (s->stop) return; }
        }
    }
    /* the billboards, farthest first */
    for (k = s->ndraw - 1; k >= 0; k--) {
        s->cur_item = MR_MAXW * MR_MAXH + s->draw[k].bill;
        billboard(s, fb, &bb[s->draw[k].bill], &s->draw[k]);
        if (s->yield && !(k & 7)) { s->yield(); if (s->stop) return; }
    }
}

#ifndef MR8          /* (the horizon and the sky belong to a scripted camera: 64K colours only) */
/* ------------------------------------------------------------------------------------------------------------------------------------------- the horizon */
void mr_horizon(MrState *s, uint16_t *fb, const MrCam *c, uint16_t col, uint16_t far_col, int height) {
    static const uint8_t RIDGE[64] = { 9, 10, 12, 13, 12, 11, 8, 7, 9, 13, 16, 17, 15, 12, 11, 12, 14, 13, 10, 8, 6, 7, 9, 10, 14, 18, 19, 17, 14, 13, 11, 9,
                                       8, 11, 12, 15, 14, 12, 9, 8, 7, 8, 11, 14, 15, 13, 12, 14, 17, 16, 13, 10, 9, 10, 12, 11, 9, 7, 8, 10, 11, 10, 9, 8 };
    const int hz = (int)((c->hy + far_below(c) + 255) >> 8);        /* the first row of floor: the land reaches down to it */
    const int turn = (c->yaw * (int)(c->fx * 25 / 4)) >> 10;        /* columns the land moves per turn: 2 pi focal lengths */
    int x, y, lo = MR_H, hi = 0;
    if (hz <= 0 || hz > MR_H) return;
    for (x = 0; x < MR_W; x++) {
        const int u = x + turn, k = (u >> 2) & 63;
        const int a = RIDGE[k], b = RIDGE[(k + 1) & 63];
        const int h = ((a * (4 - (u & 3)) + b * (u & 3)) * height) >> 6;
        int top = (int)(c->hy >> 8) - h, fe;
        uint16_t *p;
        if (top < 0) top = 0;
        fe = imin(top + (h >> 2), hz);                               /* (the farthest rows in far_col, then col: two loops, no choice per pixel) */
        for (y = top, p = fb + top * MR_W + x; y < fe; y++, p += MR_W) if (!*p) *p = far_col;
        for (; y < hz; y++, p += MR_W) if (!*p) *p = col;
        if (top < lo) lo = top;
        hi = hz;
    }
    extend_box(s, 0, MR_W, lo, hi);
}
void mr_sky(MrState *s, uint16_t *fb, const MrCam *c, uint16_t col) {
    int hz = (int)((c->hy + far_below(c) + 255) >> 8), x, y;
    if (hz <= 0) return;
    if (hz > MR_H) hz = MR_H;
    for (y = 0; y < hz; y++) {          /* two pixels a word: an empty pair (most of the sky) is one test and one store */
        uint32_t *p = (uint32_t *)(void *)(fb + y * MR_W);
        const uint32_t both = (uint32_t)col * 0x10001u;
        for (x = 0; x < MR_W / 2; x++) {
            const uint32_t w = p[x];
            if (!w) p[x] = both;
            else if (!(w & 0xFFFFu)) p[x] = w | col;
            else if (!(w >> 16)) p[x] = w | (uint32_t)col << 16;
        }
        if (s->yield && (y & 31) == 31) s->yield();
    }
    extend_box(s, 0, MR_W, 0, hz);
}
#endif
