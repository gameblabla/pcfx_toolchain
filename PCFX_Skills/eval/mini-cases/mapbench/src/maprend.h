/* maprend.h - the console's tactics map in 3D, drawn the way Doom draws (docs/PCFX-PLAN.md section 4): a heightfield on the tile grid, walked front to back
 * with one clip row per screen column. Walls are textured columns, the tops of raised tiles are horizontal spans, and everything that is not geometry (trees,
 * crates, the units) is a billboard drawn back to front afterwards, each clipped to what stood in front of it. The ground itself is not drawn here: it is
 * KING's rotating BG0 with a matrix per scanline (mr_floor), and every pixel this renderer does not claim stays transparent over it.
 *
 * The camera is the desktop's (54 degrees down, a 32 degree field) with a sheared projection: the view ray stays level and the picture is shifted, so walls
 * stay vertical on the screen and every screen row of the floor has one depth. The focal lengths are chosen so that at the point looked at, the picture matches
 * the true pitched camera.
 *
 * Units: Q8 tiles (x east, z south), heights in 1/32 tile in the map, angles 1024 to a turn (yaw 0 looks north). Pictures are 256 x 240, Y8U4V4 words,
 * 0 = transparent (mr_draw), or palette indices, 0 = transparent (mr_draw8: the same picture for a 256-colour BG1, from the 8-bit copies of the textures and
 * sprites; the caller's colours, bar_col and the cursor's, are then indices too). C99, integer only: pcfx/tests/maprend_host.c draws the console's pictures on the host. */
#ifndef MAPREND_H
#define MAPREND_H
#include <stdint.h>

#define MR_W 256
#define MR_H 240
#define MR_MAXW 32
#define MR_MAXH 32
#define MR_MAXBB 220
#define MR_TEX 32                          /* wall and top textures: 32 x 32 texels a tile */
#define MR_ZOOMS 3
#define MR_ITEMS (MR_MAXW * MR_MAXH + MR_MAXBB)     /* what a visibility set tells apart: tiles (j * MR_MAXW + i), then billboards */
#define MR_VIS_BYTES ((MR_ITEMS + 7) / 8)

typedef struct {
    int w, h;                              /* tiles */
    const uint8_t *height;                 /* w * h, 1/32 tile; 0 = floor (BG0 shows it) */
    const uint8_t *wall, *top;             /* w * h texture numbers: wall: the faces of this tile (texture n lit, n + 1 shaded), top: its flat top */
    const uint16_t *tex;                   /* MR_TEX x MR_TEX texels each */
    const uint8_t *tint;                   /* w * h, or 0: 1 = in move range, 2 = in attack range (raised tops; the floor is tinted in its bitmap) */
    /* mr_draw8 only: */
    const uint8_t *tex8;                   /* the textures as palette indices */
    const uint8_t *tint8[3];               /* [1] [2]: index -> the same brightness in the range's colour */
    const uint8_t *grey8;                  /* index -> the same brightness without colour (MR_BB_GREY) */
    uint8_t rim8, empty8;                  /* a health bar's rim and its empty part */
} MrMap;

typedef struct {
    int32_t tx, tz;                        /* the point looked at */
    int yaw, zoom;
    int32_t cx, cz;                        /* the camera over the ground */
    int32_t fx_, fz_, rx_, rz_;            /* forward and right on the ground, Q14 */
    int32_t d, h;                          /* horizontal distance to the point looked at and the camera's height, Q8 */
    int32_t hy;                            /* the horizon's screen row, Q8 (above the picture for the tactics camera) */
    int32_t fx, fy;                        /* focal lengths, pixels */
    int32_t near_;                         /* nothing nearer than this depth, Q8 tiles */
    int free_;                             /* a scripted camera (mr_look): the horizon may be in the picture */
} MrCam;
/* the scripted camera's focal lengths at the point looked at: a 40 degree field of 240 rows, the 256 wide mode's pixels being 5:4 */
#define MR_CUT_FX 264
#define MR_CUT_FY 330
#define MR_FAR (48 * 256)                  /* no floor beyond this depth (Q8 tiles) */

typedef struct {
    const uint16_t *pix;                   /* w x h, 0 = transparent */
    const uint8_t *pix8;                   /* the same as palette indices (mr_draw8) */
    int16_t w, h;
    int16_t ax, ay;                        /* the pixel that stands on the billboard's point */
    int16_t ppt;                           /* sprite pixels per tile of ground width */
} MrSprite;

#define MR_BB_FLIP 1
#define MR_BB_GREY 2                       /* drawn without colour (a unit that has acted) */
#define MR_BB_ASPECT 4                     /* the sprite was drawn with the screen's pixel shape (a unit's picture). Other art has square pixels: it takes 5 rows
                                            * for 4 columns of the screen's wide ones, so that it keeps its proportions */
#define MR_BB_FIRE 8                       /* scenery of MR_FIRE_FRAMES sprites in a row, shown in turn (the caller picks; mr_draw takes spr as it is) */
#define MR_FIRE_FRAMES 3
typedef struct {
    int32_t x, z;                          /* Q8 tiles; it stands on the ground or tile top there */
    const MrSprite *spr;                   /* 0 = nothing (only the bar) */
    uint8_t flags;
    uint8_t bar;                           /* a health bar under the feet: 0 none, else 1 + filled pixels (of MR_BAR) */
    uint16_t bar_col;
} MrBill;
#define MR_BAR 20

typedef struct {
    int16_t x0, x1, y0, y1;                /* the screen rectangle, end exclusive */
    int32_t u0, v0, du, dv;                /* the sprite pixel under the first screen pixel's centre and per screen pixel, Q16 */
    uint16_t clip;                         /* offset in the clip pool */
    uint16_t bill;
    int16_t bx, by;                        /* the foot point on the screen */
} MrDraw;

#define MR_LEVELS 8
#define MR_POOL 12000
typedef struct {
    uint8_t clip[MR_W];                    /* per column: rows from here down are covered */
    int16_t rx[MR_H][2];                   /* per row: the columns [0, 1) written (even; empty when equal) */
    /* per height level and row, a top's texture coordinates (computed when first needed in a picture; one record, so one DRAM page, per span) */
    int32_t level_h[MR_LEVELS]; int nlevels;
    uint32_t stamp;
    struct { uint32_t stamp; int32_t u, v, du, dv; } row[MR_LEVELS][MR_H];
    int16_t head[MR_MAXW * MR_MAXH], next[MR_MAXBB];    /* the billboards of each tile */
    MrDraw draw[MR_MAXBB]; int ndraw;
    uint8_t pool[MR_POOL]; int npool;
    uint16_t span_start[MR_H];
    uint8_t *seen;                         /* host only (MR_SEEN): MR_VIS_BYTES, a bit set for every item that put a pixel into the picture */
    int cur_item;
    void (*yield)(void);                   /* 0, or called every so often while a picture is drawn (the console keeps its 60 fields a second); it must not draw */
    int stop;                              /* set by yield: the picture is not wanted any more, mr_draw returns at its next yield (s->rx holds what it wrote) */
    int16_t lim[4];                        /* the rectangle mr_draw draws into (x0, x1, y0, y1, ends exclusive); x1 <= x0: the whole picture. Outside it fb is not
                                            * touched, so a picture that differs from the one in fb only there is redrawn there alone */
    int16_t L[4];                          /* (mr_draw: the rectangle in force) */
} MrState;

void mr_camera(MrCam *c, int32_t tx, int32_t tz, int yaw, int zoom);
/* a scripted camera: the eye and the point looked at (Q8 tiles; ey, ty heights). Projected like the other (the view ray stays level, the picture is shifted),
 * with focal lengths that match the true pitched camera at the point looked at */
void mr_look(MrCam *c, int32_t ex, int32_t ey, int32_t ez, int32_t tx, int32_t ty, int32_t tz);
/* the yaw (0 looks north, 1024 to a turn) of a direction on the ground */
int  mr_yaw_of(int32_t dx, int32_t dz);
/* the depth (Q8 tiles along the view) of a ground point */
int32_t mr_depth(const MrCam *c, int32_t x, int32_t z);
/* a ground point at height h (Q8) on the screen; 0 when it is at or behind the near plane */
int  mr_project(const MrCam *c, int32_t x, int32_t z, int32_t h, int *sx, int *sy);
/* one picture into fb (MR_W x MR_H words, zero where the last picture wrote: mr_clear). cursor_i/j: the tile framed (-1 none), in cursor_col.
 * vis: a visibility set (MR_VIS_BYTES; nothing makes one yet) or 0: items without their bit are not walked. */
void mr_draw(MrState *s, uint16_t *fb, const MrMap *m, const MrCam *c, const MrBill *bb, int nbb, int cursor_i, int cursor_j, uint16_t cursor_col,
             const uint8_t *vis);
/* the screen rectangle (x0, x1, y0, y1, ends exclusive, inside the picture) that billboard b standing on map m covers, its health bar included; 0: none */
int  mr_bill_box(const MrMap *m, const MrCam *c, const MrBill *b, int16_t box[4]);
/* zero what s->rx says the last picture of this buffer wrote */
void mr_clear(uint16_t *fb, int16_t (*rx)[2]);
/* the same with palette indices (src/maprend8.c): fb is MR_W x MR_H bytes */
void mr_draw8(MrState *s, uint8_t *fb, const MrMap *m, const MrCam *c, const MrBill *bb, int nbb, int cursor_i, int cursor_j, uint16_t cursor_col,
              const uint8_t *vis);
void mr_clear8(uint8_t *fb, int16_t (*rx)[2]);
/* the height (Q8) of the ground at a point */
int32_t mr_height(const MrMap *m, int32_t x, int32_t z);
/* the floor of one screen row: the ground point (Q8 tiles) under the centre of column 0 and the step per column (Q8 of Q8: 1/65536 tile).
 * 0: the row is above the horizon or farther than MR_FAR: no floor */
int  mr_floor_row(const MrCam *c, int row, int32_t *x, int32_t *z, int32_t *dx16, int32_t *dz16);
/* the distant land of a scripted camera with the horizon in the picture: a silhouette along it in `col` (`far_col` for the rows farthest up), drawn into the
 * pixels still empty. height: its mean height in rows */
void mr_horizon(MrState *s, uint16_t *fb, const MrCam *c, uint16_t col, uint16_t far_col, int height);
/* the sky of such a camera: `col` into every pixel still empty above the floor's first row. It is part of the picture, not the display's backdrop, so that a fade
 * takes it along (the front cellophane leaves the backdrop black) */
void mr_sky(MrState *s, uint16_t *fb, const MrCam *c, uint16_t col);
#endif
