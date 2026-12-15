---
name: pcfx-fast-pixels
description: Drawing 8bpp (256-colour palette) and 16bpp (64K Y8U4V4) pixels fast on PC-FX - choosing the depth by measured KRAM write cost, the RAM work frame plus changed-row upload, byte order (pixel x is byte x^1), word stores of 2/4 pixels, packed u/v stepping, shade tables, row checksums, run search with de Bruijn, magic-number division, and the V810 traps (clang memset, flag stalls, DRAM pages). Use when writing or speeding up any span, column, sprite or textured-triangle drawer, or an upload of a software frame to KRAM.
---

# Drawing pixels fast, 8bpp and 16bpp

## 0. Start here: the mechanical hunt (do this BEFORE reading the renderer)

Do not read whole source files first. Take the profile's top ~8 functions, then grep only
those for these shapes, in this order. Each one is a known, picture-preserving win.
Pick the first hit, change it, measure, keep or revert. Then the next.

```sh
fx.py prof SCENE 25                                   # or your profiler: top functions by cycles
objdump -d prog.elf --disassemble=FUNC | grep -c 'div'   # divides in a hot function (each 37–39 clk)
objdump -d prog.elf | grep -n 'jal.*memset\|jal.*memcpy\|jal.*__muldi3\|jal.*__divsi3\|jal.*__udivsi3'
grep -n ' / \| % ' src/HOTFILE.c                      # divisions in C
grep -n 'int64_t' src/HOTFILE.c                        # 64-bit products
```

| hit | fix | FE_game result |
|---|---|---|
| `x / d` where `d` is constant for the frame/camera/row (focal length, row width, scale) and the divide runs per row/column/pixel | precompute `MrDiv k = div_magic(d)` when `d` changes; replace with `div_by(x, k)` (§4) — exact, same pictures | map 541 → 536 |
| `x / z` per vertex/pixel with z in a bounded range | exact reciprocal table, `x * rcp[z] >> s` | battle 542 → 534 |
| `jal memset/memcpy` inside a draw/clear loop | explicit word stores (inline asm if clang re-idioms them) | battle 570 → 564 |
| `(int64_t)a * b >> 32` compiled to `__muldi3` or 3 `mul`s | `mul` + `mov r30` (high word) | floor 12 → 8 mul a row |
| a loop testing one bit / one byte / one pixel at a time to find runs | word at a time: skip zero words, lowest set bit `w & -w` + de Bruijn table | story 572 → 565 |
| a C tail loop for an odd count beside an asm/unrolled body | round the count to whole words, use the fast body for all | map 553 → 541 |
| same table rebuilt every frame from unchanged inputs | rebuild when the inputs change | battle 532 → 526 |

**Measure early.** The bench checks correctness (picture hashes / checksum) in seconds:
make the smallest version of the change and run it, instead of re-reading code to prove
it safe. Budget: profile → first change measured within ~15 tool calls.

**A change that removes work but measures slower** is usually an icache layout shift,
not a bad change: compare the profiler's per-function icache misses before/after. If
misses jumped in some function, retrain the layout (`make icache`) and measure both
versions on their own trained layouts before deciding (FE_game map: magic divisions
were +3% on the old layout, −1% retrained).

Rules for the loop: one change per measurement; pictures must stay identical (per-field
hashes); revert anything under the noise of a layout change unless it removes work for
certain (fewer divides/calls is a keep even at −0.5%). Do not retrain linker layouts
while comparing source changes.

Every number here is measured in FE_game (`pcfx/src/maprend.c` + `maprend8.c` 8bpp map,
`pcfx/src/pfxr.c` + `asm/pfxr_rows.S` 16bpp models, `asm/mr_span8.S`, `asm/row_sum.S`,
`src/map3d.c` uploads). Profile first ([pcfx-v810-profiling]); then this is the menu.

## 1. Pick the depth by what the display costs you

KRAM write in the active display (console lab, ns per word):

| BG being displayed | write cost |
|---|---|
| vertical blank | 566 |
| 256-colour BG (4 fetch slots of the bank) | 698 |
| 64K BG (all 8 fetch slots of the bank) | **2289** |

* **8bpp** halves the bytes and lets uploads run during the display. FE_game map switched
  BG1 64K → 256 colours: **814 → 721 fields** (−11%). Cost: a palette fit per scene
  (`tools/pal8.py`: fit entries to textures × light levels, plus a `Y8U4V4 -> index` LUT
  `[(Y>>3)<<8 | U<<4 | V]` for anything shaded at runtime).
* **16bpp (Y8U4V4)** when lighting must be smooth (Gouraud on Y) on models: shading is
  one table load, `ytab[level<<8 | Y] | (UV)`, no palette fitting. Upload only in blanks
  or into the bank nothing fetches (see [pcfx-3d-rasterizer] §8.6).

**ANTI-PATTERN:** drawing straight into KRAM under a 64K BG (3.6x a RAM store per pixel
measured). Draw into a RAM frame, upload what changed. Straight-to-KRAM only pays at
8bpp with nothing else fetching (Doom's way, [pcfx-3d-rasterizer] §1).

## 2. Byte order (8bpp)

KING shows a word's **high byte as the left pixel**; the V810 stores a halfword's low
byte at the even address. In a RAM row uploaded word-for-word, **pixel x is byte x ^ 1**:
```c
#define XO(x) ((x) ^ 1)
row[XO(x)] = c;                                  /* single pixel */
*(uint32_t *)&row[x & ~3] = (p0 << 8) | p1 | (p2 << 24) | (p3 << 16);   /* 4 pixels, x%4==0 */
```
Use one source for both depths: FE_game builds `maprend.c` twice (`maprend8.c` is
`#define MR8` + `#include "maprend.c"`) with `typedef uint8_t Px` / `uint16_t Px`.

## 3. Inner loop rules (spans, columns)

1. **Word stores**: 4 pixels per `st.w` at 8bpp, 2 at 16bpp. The texel loads and frame
   stores live in different 2 KB DRAM pages: byte-by-byte each pixel paid two page
   changes. **Group the loads, then one store** (`mr_span8.S`).
2. **Pack u and v into one register** and step with one add:
   `P = (v_int << 16 | u_int)`-style fixed point with guard bits, texel =
   `tex[(P >> s1) & m1 | (P >> s2) & m2]` — one add per pixel instead of two, two
   registers freed so the whole body stays in registers (5% of the span time).
3. **Power-of-two textures**, address = `((v >> vsh) & vmask) | ((u >> 15) & umask)` with
   the shift/masks precomputed per triangle so the result is already a byte offset.
4. **Unroll to 4, not 8**: an 8-pixel body was slower (icache, 1 KB).
5. **No flag waits**: a `Bcc` waits until 2 clk after a flag-setting ALU op ends (3 after a shift); fill that gap with useful work. `SETF` does not wait.
   Put a flag-neutral instruction (`movea`, `mov`, load) between `cmp` and branch.
   FE_game setup/vertex passes: 6121 → ~1000 stalls a field, 595 → 580 fields.
6. **Leaf asm uses only caller-saved scratch registers** (FE_game: r6–r19; never assume
   r2 is free — the compiler may use it as fp, check the objdump). The compiled span
   saved and restored ten registers per call on ~25-pixel spans.
7. Keep C as the reference; build a `-DSPAN_C` variant and compare pictures pixel for pixel.

## 4. Per-pixel work you can delete

* **Flat triangles** (one-colour footprint, decided offline): about half the per-pixel cost.
* **Tiny triangles** (1–2 px): no gradients, one colour.
* **Near-to-far with a coverage mask** instead of painter's overdraw: a 32-bit mask word
  per 32 pixels; a span fully covered costs one word test; partial spans walk clear bits.
* **Shade table** instead of a multiply: `ytab[(w >> 8 & 0x1F00) | (c >> 8)] | (c & 0xFF)`.
* Divides in setup: **magic multiply** for a divisor fixed per frame/camera
  (`n / d` → `(int64_t)m * n >> 32` then shift; mul's high word is in r30, ~half a div).
  FE_game map: three per-row divisions by camera constants → 541 → 536 fields.
  Per-vertex `2^24 / z` → an exact reciprocal table (542 → 534).

```c
typedef struct { int32_t m; int s; } MrDiv;   /* n / d for d > 0, n any sign */
static MrDiv div_magic(int32_t d) {           /* Hacker's Delight signed magic, d >= 2; once per camera, not per pixel */
    const uint32_t two31 = 0x80000000u, ad = (uint32_t)d, anc = two31 - 1u - two31 % ad;
    uint32_t q1 = two31 / anc, r1 = two31 - q1 * anc, q2 = two31 / ad, r2 = two31 - q2 * ad, delta;
    int p = 31; MrDiv k;
    do {
        p++;
        q1 *= 2u; r1 *= 2u; if (r1 >= anc) { q1++; r1 -= anc; }
        q2 *= 2u; r2 *= 2u; if (r2 >= ad) { q2++; r2 -= ad; }
        delta = ad - r2;
    } while (q1 < delta || (q1 == delta && r1 == 0));
    k.m = (int32_t)(q2 + 1u); k.s = p - 32;
    return k;
}
static inline int32_t div_by(int32_t n, MrDiv k) {
    int32_t q = (int32_t)(((int64_t)k.m * n) >> 32);   /* one mul, high word */
    if (k.m < 0) q += n;
    return (q >> k.s) + (int32_t)((uint32_t)n >> 31);
}
```
`(int64_t)a * b >> 32` must compile to ONE `mul` + `mov r30` — check the disassembly; if
the compiler emits a 64x64 sequence, use inline asm (`mul %2,%0 ; mov r30,%1`).

## 5. Clearing and copying

* **clang turns store loops into `memset`/`memcpy` calls**, and libgamefx `memset` is
  bytewise. FE_game `clear_frame`: sixteen zero stores became a memset per 32-pixel
  group; inline asm stores: 570 → 564; asm with 4 mask words a step: 549 → 542. Check the
  map/objdump for `memset` in hot code ([pcfx-v810-performance] §5).
* Clear only what was drawn (by mask / dirty rows), or nothing when the screen is fully
  covered (floor + sky).

Copy-paste row-extent clear (8bpp frame, extents `[x0, x1)` in bytes, **x0 and x1 even**
— 8bpp frames are uploaded in 16-bit words so extents are word-pair aligned; x0 may be
2 mod 4). Word stores, no memset, the alignment prologue handled:
```c
static void clear_rows8(uint8_t *fb, int16_t (*rx)[2], int h, int w) {
    int y;
    for (y = 0; y < h; y++) {
        int x0 = rx[y][0], x1 = rx[y][1];
        rx[y][0] = rx[y][1] = 0;
        if (x1 <= x0) continue;
        {
            uint8_t *p = fb + y * w + x0;
            uint8_t *e = fb + y * w + x1;
            if ((uintptr_t)p & 2) { *(uint16_t *)(void *)p = 0; p += 2; }        /* to a 4-byte boundary: 2 BYTES, not 1 */
            while (e - p >= 16) { uint32_t *q = (uint32_t *)(void *)p; q[0] = 0; q[1] = 0; q[2] = 0; q[3] = 0; p += 16; }
            while (e - p >= 4) { *(uint32_t *)(void *)p = 0; p += 4; }
            if (e - p >= 2) *(uint16_t *)(void *)p = 0;                         /* even end: at most one halfword left */
        }
    }
}
```
Build with `-mllvm -disable-loop-idiom-memset -mllvm -disable-loop-idiom-memcpy`
(the toolchain's `pcfx-rules.mk` does by default) or clang turns the loops back into a
`memset` call. Check with objdump that the function has no `jal _memset`.

## 6. Uploading a RAM frame to KRAM

* **Skip unchanged rows**: two running sums per row (`s1 += w; s2 += s1`, Fletcher-like),
  compared with last picture's; only changed rows are written. Write the sum loop with
  the 4 loads first, then the adds (a load right behind a load is a clock cheaper) —
  `asm/row_sum.S`. Sum **whole words** even for odd extents (553 → 541).
* **Runs**: keep a bitmask of changed 64-word blocks; find runs a run at a time with
  lowest-set-bit (`w & -w`) + a de Bruijn table, not bit by bit (572 → 565).
* **Upload in blanks**: start it from the field IRQ, in the vertical blank and in rows
  where the target bank is not fetched; one KING register select per run, then
  `out.w` bursts to 0x604 with auto-increment.
* Double-buffer in two KRAM banks: write the bank the display does not fetch.
* Upload only what changed in the picture: selecting a unit 705 → 442 fields
  (draw and upload just the rectangle round it).

## 7. Measured order of wins (FE_game map + battle, fields for the 48-picture bench)

1. Don't draw / don't upload (dirty rectangles, changed rows, culled tiles): −30..−40%.
2. Right depth / bank (8bpp under display, upload into unfetched bank): −10%.
3. Inner loops in asm with everything in registers, no stalls: −3..−10% each.
4. Divides → magic/tables, memset traps, icache layout retrain: −1..−2% each.
Report "same pictures" (per-field hashes equal) with every speed claim.

## Related
[pcfx-3d-rasterizer] (renderer design, §8 FE_game) · [pcfx-king-framebuffer] (KRAM ports,
bursts) · [pcfx-v810-performance] · [pcfx-v810-profiling] · [pcfx-affine-floor] ·
[pcfx-yuv-palette] · [pcfx-2d-picture]
