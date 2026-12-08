---
name: pcfx-model-conversion
description: Convert a skinned, textured 3D model from another game or a DCC export (a Wii/GameCube/PS2 rip, COLLADA, glTF, FBX) into a pack a PC-FX software renderer can draw fast - decimation targets, Y8U4V4 texture atlas, back-face and depth-sort solving offline, and the two animation encodings that work on a V810 - rigid bones (one 3x4 matrix per bone per frame, the vertex follows one bone) and baked vertex keyframes with linear interpolation, plus how to compress them. Use when a model comes from somewhere else and must run on PC-FX, or when choosing between bone and vertex animation.
---

# From a ripped / exported model to a PC-FX pack

Reference implementation: FE_game (`pcfx/tools/bake_rig.c` = rigid bones "PMD3",
`pcfx/tools/bake_mesh.c` = vertex keyframes "PMD2", `pcfx/tools/bake_pm3.py` and
`bake_tex16.py` = textures; runtime `pcfx/src/pfxr3d.c` + `asm/pfx3_verts.S` for bones,
`pcfx/src/pfxr.c pfxr_prepare` for keyframes). Numbers below are measured there
(Radiant Dawn Wii characters, 256x240 per field, 480i).

## 0. The one rule: the V810 never parses, never skins, never sees a float

Everything that can be decided offline is decided offline, by a **host tool that links the
desktop/reference pose code** (so the console's poses are exactly the reference ones):

| Offline (host, C or Python, floats fine) | On the console (V810, integers) |
|---|---|
| read COLLADA/glTF/game format, evaluate the skeleton | read a flat little-endian blob, 4-byte aligned, no pointers |
| skinning weights -> one bone per vertex (bones) or skinned positions (keyframes) | `R p + t` per vertex, or `a + (b-a) t` per vertex |
| decimate, weld, choose two-sided triangles, depth-sort bias | cull, sort by key, draw |
| texture -> Y8U4V4 atlas, power-of-two regions, flat-colour triangles | one table load per texel |
| scale the model so its bind pose is N units tall, quantise to s16 | shifts, never divides by a non-constant |

**ANTI-PATTERN:** shipping weights and doing linear-blend skinning on the V810
(4 influences x 12 mul each = 48+ multiplies a vertex, 13 clk each). Neither encoding below
does any blending of matrices per vertex.

## 1. Geometry budget and decimation

* Budget (FE_game battle, two fighters + floor at ~6 pictures/s): **~1000 triangles per
  character**, ~500 for a small map figure. Source models were 3000–7800.
* Plain quadric decimation to 1000 gave holes in the chest, black misses and a "hairy
  blob". What worked (PCFX-PORT.md "What made 1000 triangles look right"):
  1. weld by position first (rips split vertices at every UV/normal seam);
  2. decimate **per material / per body part** with a budget each (face and hands get more);
  3. keep silhouette edges; let the texture carry interior detail (eyes, mouth are a
     texture on a simple face mask);
  4. a low-poly official model of the same character (another game) beats any decimation.
* Weld again after decimation and count **slots** (unique position+normal): the vertex pass
  is per slot, the setup per triangle. FE_game: ≤ 672 slots, ≤ 1024 hard limit.

## 2. Textures

* Convert to **Y8U4V4** offline (see [pcfx-yuv-palette]); 16bpp renderer reads u16 texels,
  0 = transparent. 8bpp renderer: index through a fitted palette (`tools/pal8.py` style).
* Pack every material into one atlas of **power-of-two regions** (`log2 w`, `log2 h`
  per region): the texel address is then `((v >> vsh) & vmask) | ((u >> 15) & umask)` —
  a mask and a shift, wrap for free, no multiply.
* Shrink: a figure 40 px tall needs 32x32–64x64 textures (`--shrink`). Bigger only costs
  RAM and DRAM page changes.
* A triangle whose footprint is one colour becomes a **flat** triangle (no texture, about
  half the per-pixel cost). Keep the alpha flag only where the footprint has a
  transparent texel.

## 3. Solve visibility offline (this is what makes ≤ 1000 triangles look right)

Rip materials are usually all flagged double-sided. Drawing everything two-sided almost
doubles the work. In the baker:

1. Render the model with a z-buffer from many directions (all yaws, the console's pitch
   range, a sample of frames). A triangle is **two-sided only if its back face wins a few
   pixels somewhere**. Triangles no view ever sees are **dropped**.
2. The console paints far-to-near by mean depth (painter or near-to-far mask). That gets
   close layers wrong (scarf over dress). Paint the same views with the console's sort
   and with the z-buffer; where they disagree, vote the winner nearer: a **signed
   depth-sort bias per triangle** (5 bits in the flags byte, units of 4 sort keys).
   A few rounds of ±1, keep the set with fewest wrong pixels.

## 4. Animation: choose the encoding

| | **A. Rigid bones** ("PMD3") | **B. Vertex keyframes + lerp** ("PMD2") |
|---|---|---|
| frame data | one 3x4 matrix per bone: `nbones * 24` bytes | x y z + packed normal per slot: `nslots * 8` bytes |
| 30 bones / 600 slots | 720 B/frame | 4800 B/frame |
| a unit's whole clip set | ~100 KB | several hundred KB unless few frames / compressed |
| per vertex at runtime | 9 mul (`R p`) + projection | 3 lerps (3 mul) + full view transform |
| per bone at runtime | lerp 12 values + compose with camera (≈46 products in asm) | — |
| quality | joints stretch (one bone per vertex); no soft skin | exact skinning of the source, any deformation (cloth, faces) |
| frames needed | low (lerp between matrices is fine at 10–15 fps keys) | low too, but each costs 7x more RAM |
| best for | many units, many clips, battle/map figures | one hero model, few clips, cutscenes, soft deformation |

Both are "linear interpolation between two stored frames"; the difference is **what** is
interpolated. Lerp of a rotation matrix is not orthonormal, but between keys ≤ ~30° apart
the shrink is invisible at PC-FX resolution — do not renormalise on the console.

### 4A. Rigid bones — the baker

```c
/* per vertex: the bone with the largest weight */
for (v = 0; v < nv; v++) { best = 0; for (k = 1; k < 4; k++) if (w[v][k] > w[v][best]) best = k; bone_of[v] = j[v][best]; }
/* fold bones that move few vertices into their parent until <= MAXB remain (FE_game: 31..64) */
/* sort slots by bone: then each bone owns a contiguous span {first, count} -> no per-vertex bone index */
/* per frame, per kept bone b: M = pose_world[b] * inverse_bind[b], written as s16:
 *   r00 r01 r02 tx  r10 r11 r12 ty  r20 r21 r22 tz   rotation Q14, translation 1/4096 unit */
/* clips baked in place: hold the root's x/z translation at the clip's start; keep bob/sway */
```

Slot record (8 bytes): `s16 x, y, z` (bind pose, 1/4096 unit) `s8 nx`, `s8 ny` with the sign
of nz in ny's lowest bit (nz recovered from a table: `nz = sqrt(127² - nx² - ny²)`).

### 4A. Rigid bones — the runtime

```c
/* once per bone per picture: lerp the two key matrices, compose with (camera x instance yaw) */
for (b = 0; b < nbones; b++, A += 12, B += 12, o++) {
    int32_t M[12];
    for (k = 0; k < 12; k++) M[k] = A[k] + (((B[k] - A[k]) * t) >> 8);       /* t: 0..255 between keys */
    for (r = 0; r < 3; r++) {
        for (k = 0; k < 3; k++) o->m[r][k] = (V[r][0]*M[k] + V[r][1]*M[4+k] + V[r][2]*M[8+k]) >> 14;
        o->t[r] = T[r] + ((V[r][0]*M[3] + V[r][1]*M[7] + V[r][2]*M[11]) >> 14);
    }
    for (k = 0; k < 3; k++) o->l[k] = (M[k]*L[0] + M[4+k]*L[1] + M[8+k]*L[2]) >> 14;   /* light into bone space */
}
/* then per bone, its span of slots: no bone index per vertex, the 12 values stay in registers */
for (b = 0; b < nbones; b++) {
    const Bone *o = &bones[b];  /* load m00..m22, tx ty tz, l0 l1 l2 into locals ONCE */
    for (i = span[b].first, n = span[b].count; n; n--, i++) {
        x,y,z = slot[i];
        zv = ((m20*x + m21*y + m22*z) >> 14) + tz;           /* depth first: near-reject before x, y */
        if (zv < NEAR) { mark near; continue; }
        inv = rcp_table[zv];                                 /* NOT (1<<24)/zv: 38-clk divide; FE_game: exact table */
        xv = ((m00*x + m01*y + m02*z) >> 14) + tx;  yv = ...;
        X = CX + ((xv * (FX*inv)) >> 16);  Y = CY - ((yv * (FY*inv)) >> 16);
        light = table[(nx*l0 + ny*l1 + nz*l2) >> 14];       /* the normal is in bone space: rotate the LIGHT, not the normal */
    }
}
```

Key tricks (each measured in FE_game):
* **Rotate the light into each bone's space** (3 values per bone), not every normal
  into view space (9 mul per vertex saved).
* **Spans by bone**, not an index per vertex: the matrix lives in registers for the whole span.
* `2^24 / z` from a **reciprocal table** (z 4096..32767, two per halfword): 542 → 534 fields.
* Compose in asm with the identity `v0 m0 + v1 m1 = (v0+m1)(v1+m0) - v0 v1 - m0 m1`
  sharing `v0 v1` per row and `m0 m1` per column: 57 → 46 products a bone (515 → 509).
* Several bones per asm call (8), the vertex loop small enough for the 1 KB icache.

### 4B. Vertex keyframes + lerp — baker and runtime

Baker: pose each clip at `round(duration * FPS)` evenly spaced frames (store the real
rate per clip, Q8, so a looping clip wraps last→first one step later); write every slot's
skinned position (s16, 1/4096 unit) and packed normal (8 bytes/slot).
Use a LOW key rate (FE_game: few frames per clip; the console interpolates).

Runtime (FE_game `pfxr_prepare`): two frames A, B and `t` (0..255):

```c
typedef uint32_t __attribute__((may_alias)) u32a;   /* two s16 per 32-bit load */
for (i = 0; i < nslots; i++, V++) {
    uint32_t a0 = A[2*i], a1 = A[2*i+1], b0 = B[2*i], b1 = B[2*i+1];   /* 4 loads, grouped: one DRAM page then the other */
    int32_t x = (int16_t)a0, y = (int16_t)(a0 >> 16), z = (int16_t)a1;
    x += (((int16_t)b0 - x) * t) >> 8;  y += (((int16_t)(b0 >> 16) - y) * t) >> 8;  z += (((int16_t)b1 - z) * t) >> 8;
    /* normal: no lerp — take A's below t = 128, B's above */
    ... view transform (scale folded into the rows), outcode, light ...
}
```

* If `f0 == f1` set `t = 0` (static pose, skip nothing else: same code path).
* Load the A and B words of a slot together (each frame is its own DRAM page region:
  alternating costs a page change per load; see [pcfx-v810-performance]).

### 4C. Compression (when keyframes do not fit RAM)

Order of preference — each step costs CPU only at clip **load**, never per picture:
1. **Fewer keys** (lerp hides it). Halve the key rate before compressing anything.
2. **Bones instead of vertices** (4A): 7x smaller, usually ends the problem.
3. **Delta + entropy on the CD, decoded once into RAM**: store frame k as
   `frame[k] - frame[k-1]` (s16 deltas are small, mostly zero for still parts), then LZ4
   (fast, `asm/lz4.S`) or zstd (`asm/zstd.S`, ~560 KB/s on V810) the whole clip. Decode on
   clip change into a RAM buffer, prefix-sum the deltas, then play as 4B. See
   [pcfx-character-animation] for the PCA1/LZ4 archive and CD DMA loading.
4. Quantise further only with a host check: positions to s12 relative to a per-clip
   bounding box, normals to an octahedral byte pair. Measure the visual error offline.

**ANTI-PATTERN:** decompressing per picture (decoder in the frame budget, evicts the
renderer from the 1 KB icache). **ANTI-PATTERN:** keyframe per display field "for
smoothness" — the lerp is cheaper than the RAM.

## 5. Pack layout rules (both encodings)

* Little endian, magic + version, u32 offsets from the blob start, every section 4-byte
  aligned; the loader checks every offset against the size and returns an error code.
* Triangles 20 bytes: `u16 slot a,b,c` (CCW from outside), `u8 region`, `u8 flags`
  (alpha 1, two-sided 2, flat 4, bias bits 3..7), `u16 u0 v0 u1 v1 u2 v2` (Q12 of the
  region's size). Clip table 16 bytes: `char name[8], u16 first, u16 count, u16 fps Q8,
  u16 contact` (event time, 1/65536 of the clip).
* Put the hot per-frame arrays (slots or matrices) contiguous: the vertex pass is a
  sequential read.

## 6. Acceptance

1. Host: the baker's own z-buffer render vs the console renderer built for the host
   (`pcfx/tests/pfxr_host.c` pattern): same picture within the bias tolerance.
2. Emulator: `fx.py check` — fields count and per-field hashes ("same pictures, other
   timing" for a speed change; `DIFF` must be looked at with `fx.py look`).
3. Report triangles, slots, bones, bytes per frame, KB per unit, fields for the bench.

## Related
[pcfx-character-animation] (COLLADA rig contract, PCA1 + LZ4 archive, CD loading) ·
[pcfx-character-8bpp] (one huge mesh at 8bpp) · [pcfx-3d-rasterizer] §8 (the renderer
these packs feed) · [pcfx-fast-pixels] · [pcfx-fixed-point] · [pcfx-yuv-palette]
