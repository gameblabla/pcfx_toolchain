---
name: pcfx-software-3d
description: Software 3D on PC-FX - realistic frame budgets from measurements recorded in this bundle, fixed-point conventions, avoiding divides, triangle and span rasterization into KRAM, LOD and viewport strategy, and why there is no hardware 3D. Use when building or speeding up any 3D renderer, or when deciding whether a 3D design is feasible at all.
---

# Software 3D on the PC-FX

## 1. There is no hardware 3D

The HuC6273 "Aurora" 3D chip exists **only on the PC-FXGA development board**, not in a
retail PC-FX. Do not design around it. **Every triangle is software on the V810**, which
has only a slow FPU (keep it out of hot code), a 13-cycle multiply, a 36–38 cycle divide, no dcache and a 1 KB icache.

## 2. Budget before you design

Measured workloads recorded in this bundle:

| Workload | Content | fps |
|---|---|---|
| Raycaster | 256×240, no real 3D transform | **60** |
| BSP renderer | textured walls/floors and sprites | 15–20 |
| Textured 3D scene | ground and vehicle model | ~10 |
| Animated character | 6,246 vertices, textured, 8bpp | **2.800** |
| 6-DOF engine | full movement and collision | ~2 |
| Flat-shaded cube (`pcfx-3d-pipeline` template) | 16bpp, RAM frame + row-extent upload | **60** at 240p; **30 pairs/s** at 480i (the matched-pair ceiling) |
| FE_game character, 995 triangles (654 flat), 16bpp textured + Gouraud | 256x480i matched pairs, near to far + mask, asm fillers | ~9 pairs/s (6.6 fields a pair) |
| FE_game battle: two textured fighters, perspective floor, RAINBOW sky | 256x480i matched pairs | 5.9 pictures/s (487 fields / 48) |
| FE_game tactics map: tile walls and tops, billboards, rotated floor | 256x240, 256-colour BG1 | 5.2 pictures/s (552 fields / 48) |

These are workload-specific measurements, not a retail-hardware frame-rate guarantee;
the FE_game and cube rows are pcfxemu benchmark builds (console-fitted model) and have not
been timed on a console.
A reported `3dtankdemo` comparison was 18–19 fps on hardware versus about 60 in
Mednafen; its setup is not recorded well enough to generalize, and the cause of the gap
was not isolated. A separate hardware probe measured dense KRAM writes at 530–533 ns
per 16-bit word, so output bandwidth is a hardware budget to measure; see
[pcfx-v810-performance] §2.1 for scope and the unresolved difference from pcfxemu's
write-latch setting.

**Read that table before promising a frame rate.** A "simple spinning textured model"
is a roughly 3 fps recorded workload here. Hardware may be slower when KING output is a
bottleneck. If you need 20+ fps with real 3D, you need a raycaster/2.5D approach or a
drastically reduced pixel count.

At 21.477 MHz you have **~358,000 cycles per 60 Hz field**, ~1.07 M for a 20 fps frame.
A perspective-correct textured pixel costs roughly 10–25 cycles once loads and DRAM page
changes are counted, so **20k textured pixels is already a ~15 fps frame** with nothing
left for transform, culling or game logic. A full 256×240 screen is 61,440 pixels.

**Corollary: pixel count and output-word count are the budget.** A dense clear of one
30,720-word 256×240 8bpp page costs about 16.3–16.4 ms at the measured idle-hardware
write rate, before setup and loop overhead. Rendering every pixel is not the only cost;
budget the KRAM words that reach the output port.

## 3. Draw fewer pixels — the levers that actually work

1. **Reduce raster pixels only when the output contract permits it.** Do not silently
   replace a requested 256×240 raster with 128×120 plus nearest-neighbour expansion.
   Keep the requested raster native. A 512×256 KING affine source can be used only as an
   8bpp KRAM packing/presentation layout: one logical pixel per duplicated halfword,
   sampled with A=2.0. See [pcfx-character-8bpp].
2. **Shrink the viewport** (letterbox / cockpit surround). A smaller 3D viewport was
   measured as an effective lever for reaching 20 fps game-wide. A cockpit or HUD border
   is both a style choice and a performance one.
3. **LOD by distance.** Distance-graded flat LOD for far ground patches gained 5.5 →
   6.1 fps while changing ≤1.3% of pixels, confined to the horizon.
4. **Cull earlier and more cheaply.** Geometry work such as visibility and collision
   queries can cost as much as the rasterizer. Reducing the candidate set beat
   micro-optimizing arithmetic in a measured 3D engine.
5. **Adaptive subdivision** of perspective correction — subdivide spans only where the
   perspective error is visible.

## 4. Fixed point, and avoiding divides

Use **int32 fixed point everywhere.** Never 64-bit, never float — see
[pcfx-v810-performance] §5. A measured renderer replaced 64-bit math with 32-bit fixed
point because the wider operations pulled in libgcc helpers and ran far slower.

Common formats here: **16.16** for world coordinates, **8.8** (`Q8_8`) for compact
per-vertex data and KING affine coefficients.

```c
/* Widening 32x32->64 multiply: hardware `mul` puts the high word in r30.
 * current clang emits this for (int64_t)a*b >> 32 (the old GCC called __muldi3);
 * the V810 LLVM fork does emit one native mul. The `mov r30`, the "=&r"
 * and the r30 clobber are all load-bearing (pcfx-3d-pipeline §1b): without
 * them `hi` is an unrelated register and every vertex lands off-screen. */
static inline int FixedMul(int a, int b)   /* 16.16 * 16.16 -> 16.16 */
{
    int lo, hi;
    __asm__ ("mul %2, %0\n\t"
             "mov r30, %1"
             : "=r"(lo), "=&r"(hi)
             : "r"(b), "0"(a)
             : "r30");
    return (int)(((unsigned)lo >> 16) | ((unsigned)hi << 16));
}
```

**Divides are the enemy**: 37–39 cycles each, and a perspective-correct mapper wants one
per pixel. Standard mitigations, all used here:

- **Subdivide spans** (8 or 16 pixels) and divide once per subdivision, interpolating
  linearly between — the classic Quake approach.
- **Reciprocal tables** for `1/z` over a limited range.
- **Cheap magnitude/reciprocal approximations for rejection tests only**, keeping exact
  arithmetic for final geometry.
- Remember: a load right after a `mul`/`div` pays **no** load issue penalty. Schedule a
  dependent load there.

## 5. The rasterizer

**First choose where pixels go** ([pcfx-3d-rasterizer] §0): a 64K direct-colour picture,
or any layout where the written bank is fully fetched, is drawn into a **RAM work frame**
and only its changed rows uploaded into a bank no BG reads (FE_game, the cube template);
straight-into-KRAM spans pay only for a 256-colour picture. The FE_game design rules that
apply to any mesh renderer:

- **Near to far with a 1-bit coverage mask** instead of far-to-near painting: exactly the
  painter's picture with no overdraw (FE_game: 2.7x–3.1x overdraw → 1x), and a triangle
  whose box is all covered is dropped before its setup.
- **Pick a filler per triangle**: flat-coloured (no texel fetch), one-colour, tiny (no
  gradients, centroid colour), alpha only where the texture has transparent texels.
  Decide flat triangles offline in the asset baker.
- **Set triangles up in chunks** (64) by small passes that each fit the 1 KB icache.
- **Clear and upload row extents** (the union of the old and new picture's), not boxes or
  the screen.
- **480i**: render both fields' pictures from one 480-row raster (each edge set up once)
  and show them as a matched pair ([pcfx-3d-pipeline] §3).

For the straight-into-KRAM path: write spans, not pixels. See [pcfx-king-framebuffer] for
the layout (one word = two horizontal pixels, left pixel in the **high** byte).

- **Set the KRAM write address once per span**, then burst direct inline `out.h` stores
  through the framebuffer helpers. Never call `king_kram_write()` or re-address per pixel.
- **Work in pixel pairs.** The natural unit is a word = 2 pixels. Rasterize to even
  boundaries where you can; it halves your I/O writes.
- **Batch texture+colormap loads 4 pixels at a time** to avoid the 2 KiB DRAM page
  thrash — the single biggest per-pixel win found here (§4 of [pcfx-v810-performance]).
- **Schedule independent work between KRAM data writes** on retail hardware, while
  preserving clustered main-RAM loads. The emulator's consecutive-OUT instruction
  penalty does not describe the full KING drain wait; do not use dummy NOPs as a
  throughput fix ([pcfx-v810-performance] §2.1).
- **Keep the inner loop under 1 KB** or it evicts itself from the icache every iteration.
- Painter's algorithm with a sort is usually cheaper than a Z-buffer: a Z-buffer costs a
  read-modify-write per pixel and 60 KB of RAM you probably need elsewhere. Sort with a
  counting sort over depth keys, and draw near to far against a coverage mask (above).
- Skip the screen clear if the scene covers the screen anyway.

## 6. Where the time actually goes

From a detailed 2 fps software-3D profile:

| Cost | Share of field |
|---|---|
| DRAM page penalties | **24.96%** |
| I-cache misses (20.3% miss rate) | 2 cyc each + refill |
| Conditional branches | 6.26% |
| Flag-use stalls | 4.98% |
| `LD_W` alone | 17.4% of opcode cycles |
| `MUL` / `DIV` | 4.96% / 2.51% |

FE_game's battle after its optimisation rounds (480i, two fighters, pcfxemu): textured
filler 15%, vertices 11%, the floor's per-line affine IRQ 7%, fetch 7%, flat filler 7%,
edges 7%, gradients 7%, cull 5%; `mul` ~13% of the cycles (16 a vertex, ~20 a textured
triangle: what remains is needed), flag stalls 1.8%, ~2150 icache misses a field. Once
memory, icache and stalls are fixed, multiplies do show up — but as a floor, not a lever.

**Loads and memory locality dominate, not arithmetic.** The lesson from this profile:
"reducing memory/page pressure is at least as important as replacing another multiply".
Profile before assuming your divides are the problem — usually they are not.

## 7. Process

1. Get a **static** scene on screen first (one triangle, flat shaded). Screenshot it.
2. Add transform, then texturing, then lighting — screenshotting each step.
3. Profile (`PROFILE=1`) and find the real cost; do not guess.
4. Attack pixel count first, then memory locality, then instructions.
5. A/B every change with `make clean`, and reject results inside ±3%.
6. Compare screenshots to catch silent visual regressions. Require zero changed pixels
   for bit-exact stages and set an explicit pixel-difference bound for lossy steps.

## 8. Dynamic character rendering and predetermined animation acceleration

For skinned characters, separate three concerns:

```text
authoring base: mesh + UVs + skin controller + inverse binds + skeleton
animation clip: compatible matrix tracks converted to object-space vertex frames
renderer: live world transform + projection + cull + sort + texture + outline
```

Preserve vertices that share a bind position but have different influence signatures.
Position-only deduplication creates cracks when those vertices deform differently.

Object-space pre-skinned clips are not screen-pose caching: translation, yaw, zoom, camera,
projection, clipping, sorting and pixels remain live. For predetermined clips, an optional
face-schedule cache may precompute only visible painter order per animation frame. It must
fall back to dynamic culling/sorting whenever yaw or visibility assumptions change.

Do not show “live FPS” from raster wraps sampled only between long renderer stages. Use the
emulator profiler and RAM `nframe` deltas. A build-stamped decimal HUD value is acceptable
when timer/IRQ code is deliberately forbidden.

## Related

[pcfx-v810-performance] (read first) · [pcfx-king-framebuffer] · [pcfx-emulator-testing] ·
[pcfx-character-8bpp]. The measured results and design lessons needed for this workflow
are summarized in this bundle.
