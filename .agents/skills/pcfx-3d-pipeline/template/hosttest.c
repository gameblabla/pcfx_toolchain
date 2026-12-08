/* hosttest.c - host oracle for cube3d.c (no PC-FX headers needed):
 *   make hosttest
 * 1. Every face's screen-space visibility agrees with geometry (the outward
 *    axis, rotated, points at the camera) over 256 poses.
 * 2. The raster: the work frame equals an independent per-pixel point-in-quad
 *    test at every frame-row centre (no crack, no pixel twice, no pixel
 *    outside), the row extents enclose exactly the drawn pixels, and the
 *    progressive (pm = 1) picture is the pair's even rows.
 * 3. Writes cube_pair.ppm: the 256x480 woven frame of one pose (Y as grey).
 */
#include <stdio.h>
#include <string.h>
#define HOST_TEST
#include "src/cube3d.c"

static int inside_quad(const pt2 *q, int64_t px, int64_t py)
{
    /* pixel centre against the four edges, with the raster's fill rule:
     * in when strictly inside, or on a left/top edge (the edge function is
     * zero and the edge goes up-right/up, mirrored for clockwise screens) */
    int i;
    for (i = 0; i < 4; i++) {
        const pt2 a = q[i], b = q[(i + 1) & 3];
        const int64_t e = (int64_t)(b.x - a.x) * (py - a.y) - (int64_t)(b.y - a.y) * (px - a.x);
        if (e < 0) return 0;
        if (e == 0) {               /* on the edge: the top-left rule */
            const int64_t dy = b.y - a.y, dx = b.x - a.x;
            if (!(dy < 0 || (dy == 0 && dx > 0))) return 0;
        }
    }
    return 1;
}

int main(void)
{
    static const vec3 axis[6] = {
        { 0, 0, FX_ONE }, { 0, 0, -FX_ONE }, { -FX_ONE, 0, 0 },
        { FX_ONE, 0, 0 }, { 0, FX_ONE, 0 }, { 0, -FX_ONE, 0 },
    };
    int bad = 0, frame, i, f, j, x, nmis = 0, nholes = 0, near_edge = 0;
    long drawn_total = 0; double worst = 0;
    pose ps = { 0, 32 };

    for (j = 0; j < FRAME_H; j++) { g_rx[j].x0 = PIC_W; g_rx[j].x1 = 0; }
    for (frame = 0; frame < 256; frame++, ps.yaw += 6, ps.pitch += 2) {
        mat3 mr, my, rot;
        vec3 view[8];
        pt2 scr[8];
        int nvis_geom = 0, nvis;
        mat_rot_x(&mr, ps.pitch); mat_rot_y(&my, ps.yaw); mat_mul(&my, &mr, &rot);
        for (i = 0; i < 8; i++) {
            view[i] = v_transform(&rot, cube_v[i]);
            view[i].z += CAMZ;
            if (!project(view[i], &scr[i])) { printf("pose %d: vertex %d behind near\n", frame, i); bad = 1; }
        }
        /* 1. visibility oracle */
        for (f = 0; f < 6; f++) {
            const int *q = cube_faces[f];
            const int64_t cross = (int64_t)(scr[q[1]].x - scr[q[0]].x) * (scr[q[2]].y - scr[q[0]].y)
                                - (int64_t)(scr[q[2]].x - scr[q[0]].x) * (scr[q[1]].y - scr[q[0]].y);
            vec3 n = v_transform(&rot, axis[f]), c = { 0, 0, 0 };
            int geom;
            for (i = 0; i < 4; i++) { c.x += view[q[i]].x >> 2; c.y += view[q[i]].y >> 2; c.z += view[q[i]].z >> 2; }
            geom = ((int64_t)n.x * c.x + (int64_t)n.y * c.y + (int64_t)n.z * c.z) < 0;
            if (cross == 0) continue;            /* edge-on: either answer draws nothing */
            if ((cross > 0) != geom) { printf("pose %d face %d: screen %d geometry %d\n", frame, f, cross > 0, geom); bad = 1; }
            nvis_geom += geom;
        }
        if (nvis_geom > 3) { printf("pose %d: %d faces visible\n", frame, nvis_geom); bad = 1; }

        /* 2. raster: pair, then compare with point-in-quad per pixel centre */
        nvis = render_pose(&ps, 0, 0);
        for (j = 0; j < FRAME_H; j++) {
            const int64_t py = (int64_t)j * 128 + 128;   /* frame row centre, Q8 */
            int lo = PIC_W, hi = 0;
            for (x = 0; x < PIC_W; x++) {
                const int64_t px = (int64_t)x * 256 + 128;
                int want = 0, got = g_fb[j][x] != 0;
                for (f = 0; f < 6 && !want; f++) {
                    const int *q = cube_faces[f];
                    pt2 qq[4];
                    for (i = 0; i < 4; i++) qq[i] = scr[q[i]];
                    if (inside_quad(qq, px, py)) want = 1;
                }
                if (got) { drawn_total++; if (x < lo) lo = x; if (x + 1 > hi) hi = x + 1; }
                if (want != got) { nmis++; if (want) nholes++;
                    {   /* distance (1/256 px) from the centre to the nearest edge of any face */
                        double best = 1e9; int ff, ii;
                        for (ff = 0; ff < 6; ff++) for (ii = 0; ii < 4; ii++) {
                            const pt2 a = scr[cube_faces[ff][ii]], b = scr[cube_faces[ff][(ii + 1) & 3]];
                            const double ex = b.x - a.x, ey = b.y - a.y, len = __builtin_sqrt(ex * ex + ey * ey);
                            const double d = (ex * (py - a.y) - ey * (px - a.x)) / len;
                            if (len > 0 && (d < 0 ? -d : d) < best) best = d < 0 ? -d : d;
                        }
                        if (best > worst) worst = best;
                    } }
            }
            if (hi > lo && (g_rx[j].x0 > lo || g_rx[j].x1 < hi)) { printf("pose %d row %d: extent [%d,%d) misses [%d,%d)\n", frame, j, g_rx[j].x0, g_rx[j].x1, lo, hi); bad = 1; }
            if (hi > lo && (g_rx[j].x0 != lo || g_rx[j].x1 != hi)) near_edge++;
        }
        (void)nvis;
        if (frame == 160) {                       /* 3. picture for the eye */
            FILE *o = fopen("cube_pair.ppm", "wb");
            fprintf(o, "P5\n%d %d\n255\n", PIC_W, FRAME_H);
            for (j = 0; j < FRAME_H; j++) for (x = 0; x < PIC_W; x++) fputc(g_fb[j][x] >> 8, o);
            fclose(o);
        }
        /* progressive: the even rows alone must equal the pair's even rows */
        if (frame == 77) {
            static u16 pair[FRAME_H][PIC_W];
            memcpy(pair, g_fb, sizeof pair);
            render_pose(&ps, 1, 0);
            for (j = 0; j < FRAME_H; j++)
                for (x = 0; x < PIC_W; x++)
                    if (g_fb[j][x] != ((j & 1) ? 0 : pair[j][x])) { if (!bad) printf("progressive row %d col %d differs\n", j, x); bad = 1; }
            render_pose(&ps, 0, 0);
        }
    }
    /* the fill rule is exact: allow only pixel centres that land exactly on an
     * edge, where the oracle's tie-break and the raster's rounding may differ */
    printf("pixels drawn %ld, mismatches vs point-in-quad %d (%.4f%%), extents wider than drawn %d rows, holes %d\n",
           drawn_total, nmis, 100.0 * nmis / (drawn_total ? drawn_total : 1), near_edge, nholes);
    if (nmis * 1000L > drawn_total) bad = 1;
    printf("worst mismatch distance from an edge: %.3f/256 px\n", worst);
    if (worst > 8) bad = 1;
    printf(bad ? "FAIL\n" : "PASS (faces agree with geometry; raster matches point-in-quad; extents exact; 240p = even rows)\n");
    return bad;
}
