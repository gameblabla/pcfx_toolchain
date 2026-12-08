---
name: pcfx-3d-rasterizer
description: Writing fast 3D rasterizers on PC-FX - the reference design (FE_game's 16bpp field-aware 480i / progressive renderer - RAM work frame, near-to-far coverage mask, one 480-row pair raster, row-extent uploads into the KRAM bank nothing fetches, per-field KING IRQ), when to draw straight into KRAM instead (Doom's 8bpp way), span/row kernels in C and V810 assembly, DRAM-page load clustering, flag-stall dodging, triangle setup in passes sized for the 1 KB icache, edge stepping without divides, and clipping. Use when designing, writing or speeding up a triangle/span/column rasterizer, a texture mapper, an interlaced (480i) renderer, or any per-pixel inner loop.
---

# Rasterizer inner loops

This is the code that actually burns the frame. [pcfx-software-3d] decides *what* to
draw; this skill is *how* the pixels get written. Read [pcfx-v810-profiling] first —
every technique here was adopted because a profile demanded it, and each one has a
measured cost that may not apply to your renderer.

**Start with §0 and §8.** §8 is the gold-standard design in this workspace: FE_game's
renderer (a ~1000-triangle textured, Gouraud-lit character in 16bpp at 256x480
interlaced, two fighters plus a perspective floor in battle, a tile world on the map).
§1–§4 describe the other output model (Doom's: pixels straight into KRAM through the
data port), which is right only for a 256-colour (or smaller) picture.

## 0. First decision: where do the pixels go?

| Picture | Draw into | Why (measured) |
|---|---|---|
| 64K direct colour (Y8U4V4), any size; or a layout where both KRAM banks are fully fetched (64K BG + a rotated BG) | **RAM work frame, then upload changed rows** (§8) | A 64K BG takes all 8 fetch slots of its bank: a CPU word into that bank waits for KING. Console lab: **2289 ns a word under a 64K BG1 vs 566 ns in a blank**. FE_game measured drawing through the port at 3.6x the cost of a RAM store (emulator, fitted to console data). |
| 256-colour BG (4 of 8 slots), no other BG in that bank | **Straight into KRAM** (§1–§4) is viable | Console lab: **698 ns a word under a 256-colour BG1**, vs 566 in a blank. Half the slots busy costs almost nothing; all eight is what hurts (StarSoldier3D DIAG7 console photos, slots busy 0/1/2/4/8: 567/599/698/715/2545 ns; those photos read ~1.5x slow across the board, so trust the ratios). Caveat: a KRAM word is two 8bpp pixels and has no byte write, so columns and transparent pixels need the neighbour or doubled pixels. |
| Any picture uploaded into a bank **no BG fetches** | RAM frame + upload at full rate | Writes drain at the idle rate (~530 ns console probe, §2.1 of [pcfx-v810-performance]); this is why §8 keeps each picture in its own bank and shows the other one while it uploads. |

Sources: FE_game `docs/PCFX-PORT.md` ("Drawing through the data port", KRAM lab page 1,
console photos in `hw_results/`), StarSoldier3D DIAG7/DIAG12 console pages. The emulator's
fitted model gives 1560 ns / 600 ns / 376 ns for the same three cases — lower than the
console; measure an upload-heavy renderer on hardware.

## 1. Drawing straight into KRAM: a KING write cursor, not a pointer

This section (through §4) is the Doom PC-FX model: an 8bpp picture whose BG takes at
most 4 of its bank's 8 fetch slots (§0). For a 64K picture, or both banks busy, draw into
RAM instead (§8).

Here you do not write pixels through a C pointer. You program KING's KRAM address once,
then **stream halfwords to a single I/O port**, and the address auto-increments:

```c
/* kram_set_write_inline() emits KRAM_AWR without a call. */
kram_set_write_inline(FB_span, 1);      /* set the cursor once, per span   */
kram_begin_burst();                     /* select KRAM_DATA once            */
for (i = 0; i < count; i++)
    kram_write_latched(pixel_pair);     /* each write advances the cursor  */
```

Consequences that shape every loop here:

- **KING BG0 8bpp stores the left/even-x pixel in bits 15..8 and the right/odd-x
  pixel in bits 7..0.** Pack a pair as `(left << 8) | right`. A 256-pixel row is 128
  words. This is the numeric word KING consumes; do not infer pixel lanes from V810
  or host RAM byte order. A little-endian halfword load from a byte stream `[left,
  right]` reverses the numeric pair unless it is swapped. At a span edge, write an
  even-x pixel to the high byte and an odd-x pixel to the low byte. See
  [pcfx-king-framebuffer] §2.
- This byte-lane rule is for indexed pixels. The 2bpp and 4bpp indexed modes also put
  leftmost pixels in the more-significant fields, while 64K HiColor stores one
  Y8U4V4 `u16` per pixel; byte arrays for the V810 serialize that word little-endian
  (low byte first). Do not treat its two bytes as neighboring pixels. 16M has its own
  YUV888 pair layout; see [pcfx-2d-picture].
- **Setting the cursor costs a port write**, so amortize it: set once per span, never
  per pixel. Horizontal spans are cheap; vertical columns need a stride and are why
  column drawers differ from span drawers.
- **`out.h` and `in.h` are the most expensive instructions on this machine** — a real
  profile measured `IN_H` at **CPI 6.23**. Never read back a port you could have kept
  in a register. Never re-read the raster you already sampled.
- In pcfxemu, consecutive `out.h` writes have a +1 instruction-model cycle penalty.
  Retail hardware adds KING KRAM write backpressure: the direct idle-bank probe measured
  530–533 ns per dense 16-bit write. Put useful independent work between KRAM stores
  when the data dependencies allow it; do not insert dummy NOPs. See
  [pcfx-v810-performance] §2.1 for the scoped measurement and unresolved emulator
  discrepancy.

## 2. The C span kernel — write this first

Always start in C. It is correct, it is the reference for the asm, and on this
compiler it is often within a few percent.

```c
typedef struct {
    uint32_t position;      /* packed 16.16 u in high bits, v in low — see below */
    uint32_t step;
    const uint8_t *source;  /* the texture / flat                                */
    const uint16_t *colormap; /* light level -> YUV word                         */
} draw_span_vars_t;

void draw_span_c(unsigned count, const draw_span_vars_t *dsv)
{
    uint32_t pos = dsv->position, step = dsv->step;
    const uint8_t  *src = dsv->source;
    const uint16_t *cmap = dsv->colormap;

    while (count--) {
        /* one packed add steps both u and v — no per-axis bookkeeping */
        unsigned texel = ((pos >> 5) & 0x07e0) | (pos >> 27);
        out_h(0x604, cmap[src[texel]]);
        pos += step;
    }
}
```

The **packed coordinate** is the important trick: `u` and `v` live in one 32-bit word
at different shifts, so a single `add` steps both, and the texel index is extracted
with shifts and a mask instead of two multiplies. The masks above are for a 64×64
texture; adjust the shift/mask pair for other sizes and keep them powers of two.

Everything is integer — see [pcfx-fixed-point]. There are no divides in the loop: `du`
and `dv` were computed once per span by the caller.

## 3. The DRAM-page problem, and load clustering

This is the PC-FX-specific technique, and the reason the hottest drawer in `doom-pcfx`
is hand-written assembly. It is worth understanding even if you never write asm.

Main RAM is paged in **2 KiB** units with **one** globally-open page. Leaving the open
page costs **+3 cycles**. The C loop above does, per pixel:

1. `src[texel]` — a load from the 2 KiB-aligned flat
2. `cmap[...]` — a load from the 512-byte colormap, in a *different* page

So every single pixel changed the open page **twice**: **+6 cycles/pixel**, measured at
~2.2 ms per frame on a 10.4k-span-pixel frame. This does not show up as a "slow
instruction"; it shows up as inflated CPI on `LD_B`/`LD_H` and a large
`data=` figure in the DRAM block of the profile.

**The fix is to cluster loads from the same page.** Process four pixels at a time:
compute four texel addresses (ALU only), then four `ld.b` back to back, then four
colormap addresses, then four `ld.h` back to back, then four `out.h`. That is
**2 page changes per 4 pixels instead of 8**, and clustering also drops each load's own
penalty from +2 (a load after an ALU op) to +1 (a load after another load).

You can express this in C and often get most of the benefit:

```c
void draw_span_c4(unsigned count, const draw_span_vars_t *dsv)
{
    uint32_t pos = dsv->position, step = dsv->step;
    const uint8_t *src = dsv->source; const uint16_t *cmap = dsv->colormap;

    while (count >= 4) {
        unsigned t0,t1,t2,t3; unsigned b0,b1,b2,b3;
        t0 = ((pos>>5)&0x07e0)|(pos>>27); pos += step;   /* addresses first */
        t1 = ((pos>>5)&0x07e0)|(pos>>27); pos += step;
        t2 = ((pos>>5)&0x07e0)|(pos>>27); pos += step;
        t3 = ((pos>>5)&0x07e0)|(pos>>27); pos += step;
        b0 = src[t0]; b1 = src[t1]; b2 = src[t2]; b3 = src[t3];  /* clustered */
        out_h(0x604, cmap[b0]); out_h(0x604, cmap[b1]);
        out_h(0x604, cmap[b2]); out_h(0x604, cmap[b3]);
        count -= 4;
    }
    while (count--) { /* scalar tail, exactly as in §2 */ }
}
```

**Check it worked**: `data=` in the DRAM block should fall roughly 4×. If it did not,
the compiler re-ordered your loads back together with the uses — that is when you drop
to assembly.

## 4. The assembly kernel, and the two tricks in its tail

`vendor/doompcfx/platform/pcfx_span32.S` is the reference (**21.6% of all measured cycles**
in that game, so it earned the effort). The body is the four-at-a-time clustering
above. The instructive part is the loop tail:

```asm
    out.h   r11, 0x604[r0]
    out.h   r12, 0x604[r0]
    out.h   r13, 0x604[r0]
    /* The loop test sits between the third and fourth write: out.h neither
     * writes nor reads flags, so it dodges the profiler's +2 flag-use stall
     * and consecutive-OUT pairing penalty. */
    add     -4, r6
    cmp     4, r6
    out.h   r14, 0x604[r0]
    bnl     1b
```

Two separate wins from one placement:

- **The flag-use stall is dodged.** A `Bcc` immediately after the `cmp` that set the
  flags stalls +2 cycles. Putting the flag-neutral `out.h` between them reclaims it.
  A real profile showed 99.6% of branches stalling, costing **18.6% of the frame** —
  this is usually the biggest free win available ([pcfx-v810-profiling] §5).
- **The profiler's consecutive-`out.h` pairing penalty is broken** by separating the
  fourth write from the third.

Also note: `r6..r19` are caller-saved in the V810 ABI (clang keeps the v810-gcc convention), so a leaf kernel like this
needs **no stack frame** — no prologue, no epilogue, just `jmp [lp]`.

This tail scheduling avoids the profiler's flag stall and consecutive-OUT penalty. It
does not remove KING's separate real-hardware KRAM drain wait. The four-write burst
shape above is an emulator-tested reference; for a retail target, compare a schedule
that places useful next-pixel work between stores, while keeping the clustered DRAM
loads and output order intact.

And the placement matters as much as the code: the kernel lives in its own
`.pcfx_span32hot` section because in ordinary `.text` it overlapped its own caller by
~290 bytes and the two evicted each other **15.2k times per frame** in the 1 KB
direct-mapped icache. Put hot kernels in a dedicated section and tune the offset as a
build knob ([pcfx-optimize-loop]).

**Bit-exactness is the acceptance test.** The asm drawer must produce output identical
to the C one — same texel index, same colormap word, same write order. Keep the C
version compiled in behind a flag and diff a screenshot; that is how you know a
scheduling change did not also change what you drew.

## 5. Edge stepping without divides

Per-edge setup does the division once; the loop only adds.

```c
/* One divide per edge, never per scanline. */
static inline fx16_16 edge_step(int y0, int y1, fx16_16 x0, fx16_16 x1)
{
    int dy = y1 - y0;
    return dy ? (fx16_16)((((int64_t)(x1 - x0)) << FX_SHIFT) / (dy << FX_SHIFT)) : 0;
}

for (y = y0; y < y1; y++) {
    int xl = FX_TO_INT(xleft), xr = FX_TO_INT(xright);
    if (xr > xl) draw_span_c4(xr - xl, &dsv);   /* set up dsv for this scanline */
    xleft += dxl; xright += dxr;
}
```

Two rules that prevent the classic artefacts:

- **Fill convention must be consistent** — top-left, everywhere. Otherwise adjacent
  triangles either double-draw shared edges (visible with any blending) or leave
  1-pixel cracks.
- **Recompute shared edges from endpoints, do not accumulate** across a long edge, or
  rounding drift opens seams between triangles ([pcfx-fixed-point] §5c).

## 6. Clip before you rasterize

The cheapest pixel is the one you never consider.

- **Reject whole triangles first**: backface (sign of the 2D cross product — no
  normalization, no divide), then bounding box against the viewport, then near plane.
- **Clip spans to the viewport in the caller**, so the inner loop has no per-pixel
  bounds test. A branch per pixel is 1–3 cycles plus a probable flag stall; at
  10k pixels/frame that is real money.
- **Near-plane clipping is mandatory** — a vertex at or behind the eye makes the
  perspective divide explode and writes garbage across KRAM. Clip in view space
  before projecting, always.

## 7. Order of work when the rasterizer is too slow

Do these in order; the early ones dominate:

1. **Draw fewer pixels.** LOD, smaller viewport, fewer subdivisions. Nothing below
   competes with this ([pcfx-software-3d] §3). For a mesh, **never draw a pixel twice**:
   near to far with a coverage mask (§8.4) took FE_game's character from 2.7x overdraw
   (body) / 3.1x (close-up) to exactly 1x.
2. **Write fewer KRAM words.** Upload only each row's changed extent (§8.6); skip rows
   whose content did not change; put the written picture in a bank nothing fetches.
3. **Clip earlier** (§6) and **drop hidden triangles before their setup** (§8.4).
4. **Cluster loads** for the DRAM page (§3) — check `data=` in the profile; keep the data a
   loop reads together in one record (§8.7).
5. **Fix icache conflicts** — passes sized under 1 KB, then a layout trained on traces
   ([pcfx-optimize-loop], §8.7).
6. **Dodge flag stalls and taken branches** (§4, §8.7).
7. **Hand-schedule the kernel** — last, and only for a pass the profile shows is
   >10% of the frame. In FE_game every asm pass kept its C twin as the bit-exact
   reference (§8.8).

Do not start at hand-scheduling. Every project here that did, wasted the effort.

## 8. The gold standard: FE_game's 16bpp field-aware renderer

FE_game (the Radiant Dawn port tree, `pcfx/src/pfxr.c`, `pcfx/asm/pfxr_rows.S`,
`pcfx/asm/pfxr_setup.S`, `docs/PCFX-PORT.md`) is the fastest and most complete PC-FX
3D renderer in this workspace. Its numbers are **pcfxemu** measurements (the console-
fitted model) unless marked console; "fields a picture" is from its benchmark builds
that draw a fixed sequence, so two builds compare exactly. A small, verified
implementation of §8.1–§8.6 is the cube template in [pcfx-3d-pipeline]; copy that,
not this prose.

### 8.1 Pixels, pictures and the display

- **KING 64K direct colour** (Y8U4V4 per pixel, **Y = 0 is transparent**): every texture
  keeps its own colours, shading is smooth, no shared palette. Lighting scales Y through
  a table (`ytab[32 levels][256]`), U and V are kept. Baked textures are Y8U4V4 too.
- **480i field-aware.** TETSU interlaced, 256x240 per field. The even and odd fields each
  get their **own** 256x240 picture, the odd one sampled **half a row lower** (in pcfxemu
  ≥ 9802a2d and Mednafen: TETSU status bit 14 = 1 is the lower field; older pcfxemu had it
  the other way and showed every line pair swapped; **not checked on a console**). Shown
  E, O, E, O, the two fields carry 480 independent rows.
- **Matched pairs** (default): both parities come from one pose and are shown together
  from one field on: no combing, at most 30 pairs a second. **Independent pictures**
  (each parity its own instant): twice the rate, but a turning model combs visibly.
- **Progressive** (the map, cutscenes): one 256x240 picture, TETSU 262 lines, the same
  raster with only the even rows (§8.3).

### 8.2 KRAM banks, the microprogram and the per-field IRQ

KRAM is two 16-bit DRAM chips: **bank A and bank B = word address bit 17**, each with its
own bus. Pages (bit 31 / register 0x0F) are halves of the same chips and share the bus,
so separating buffers by page gains nothing; **separate them by bank**. A BG fetches
through 8 microprogram slots per bank, and **a slot word reads the bank it sits in**
(slots 0..7 bank A, 8..15 bank B). A 64K BG takes all 8 slots of its bank; a CPU write
waits only while the BGs fetch from *its* bank (console: a microprogram in bank A never
slowed writes to bank B).

So: each parity's picture lives in its own bank, and a **KING raster IRQ at line 8**
(vertical blank; the picture starts at line 22) rewrites, every field, the microprogram
(slots of the shown picture's bank = `BG_CG_0..7`, the rest NOP or the other BG), the
BG's CG address (registers 0x21/0x23 for BG0/BG0SUB, 0x25 for BG1; 1024-word units),
priority and scroll for the picture to show. The long render in the main loop never has
to meet a field boundary. The handler:

```c
__asm__ volatile ("in.h 0x600[r0], %0" : "=r"(ar));  /* interrupted select; acks the IRQ */
if (ar & 0x800u) {           /* the raster cause only: an ADPCM/SCSI cause taken for the */
    field = tetsu_get_field() & 1u;  /* field's hid a BG and tore a picture (FE battle) */
    /* reg 0x15 = 0; reg 0x13 = 0; select 0x14; 16 slot words; reg 0x15 = 1;
       reg 0x21/0x23 = shown address >> 10; reg 0x44 = 8 (re-arm) */
}
__asm__ volatile ("out.h %0, 0x600[r0]" : : "r"((u16)(ar & 0x7Fu)) : "memory");
```

Setup: `irq_set_handler(0xD, fn)` (libgamefx's C shim saves r1, r6..r19, r30, lp),
`irq_set_mask(0xFB)` (level 13 only), `irq_set_level(8)`, KING reg 0x44 = line, reg 0x40
= 2 (raster IRQ on), `irq_enable()`. **Every interrupt handler that touches KING must
restore the register select**, or the main loop's KRAM stream continues into the wrong
register.

### 8.3 One 480-row raster for both pictures

The pair is **one raster of 480 frame rows**: frame row j is sampled at picture
y = (j + 1) / 2, i.e. its centre is `j * 128 + 128` in Q8 picture rows. Even j is row
j/2 of the even picture (centre r + 0.5), odd j is row j>>1 of the odd picture (centre
r + 1, half a row lower). Each triangle's edges are set up **once for both pictures** and
one loop walks its rows half a picture row at a time. One picture (progressive, or
independent mode) walks the same rows and skips the other parity's:
`if ((j ^ pv) & pm) skip` with pm = 0 for the pair, pm = 1, pv = parity for one.

The RAM work frame is 256 x 480 words, the two parities woven (row j = row j>>1 of parity
j&1), **zero wherever nothing is drawn** — the renderer relies on that.

Fill rule used throughout: a row or pixel is in when its centre is at or right of /
below the left / top edge and left of / above the right / bottom one, with the same
rounding formula for every edge (`xs = (x_left + 0x7FFF) >> 16`, `xe = (x_right +
0x7FFF) >> 16`, x in Q16): shared edges neither crack nor double-draw.

### 8.4 Visibility: near to far with a coverage mask

- Painter's order by counting sort over 2048 depth keys (mean depth + a per-material bias
  so painted-on eyes sort in front of skin + a per-triangle bias fitted offline against a
  z-buffer, `bake_mesh.c`: fixed scarf/dress order errors, −56% wrong pixels).
- Drawn **near to far**, the exact reverse of a stable far-to-near order (among equal keys
  the later triangle first), and **a pixel already drawn is never drawn again** — which
  is exactly the painter's picture without its overdraw.
- A **bit per pixel** mask of the frame (8 words a 256-pixel row) records what is drawn.
  It is exact (an alpha-tested triangle sets only the bits of pixels it drew), so the
  fillers test bits, not the frame: a span inside one mask word sets its bits and draws
  only the pixels whose bit was clear, walking those bits; **a span that is all drawn
  costs one word test and writes nothing**.
- A chunk's triangles whose box (rows, columns widened by edge rounding) is **all drawn
  already are dropped before their setup** (`tri_cull`). Testing again just before
  drawing cost more than it saved.
- About half the model's triangles add no pixel. A convex mesh after back-face culling
  needs none of this (the cube template has no sort and no mask).

### 8.5 Triangle setup: passes, kinds, reduced precision

- Prepare per pose: blend two baked frames, transform with one matrix pre-scaled by the
  camera scale (32-bit products), outcode, light level front and back, in one loop; then
  cull + depth key + counting sort. A vertex's results are one record (`PfxVert`, 32
  bytes: one shift finds it) so a triangle reads 3 records, not 3 x N arrays.
- Visible triangles are set up **64 at a time by small separate passes** (fetch + y-sort;
  hidden test; plane gradients; edges and their steps), then the chunk is drawn. Each
  pass is `noinline` and under 1 KB, so its code is loaded into the icache once per chunk.
- **Triangle kinds**, decided per triangle, each with its own filler:
  - textured + Gouraud (`rows_fill`): texel → shade table by light level;
  - **flat** (`PFXR_TRI_FLAT`, decided offline: the texture footprint is one colour): the
    same Gouraud light on a constant colour, no texel fetch, no u v stepping or
    gradients. Two thirds of the character's surface; about half the per-pixel cost;
  - **solid** (flat and all three corners on the same light level): one colour;
  - **tiny** (< ~1.5 px² and a box under 6 px; a third of the visible triangles): no
    gradients, one colour (texel at the centroid), pixel centres tested with stepped
    edge functions set up in the edge pass;
  - alpha-tested (only where the texture actually has transparent texels: 106 of 2926).
- Gradients in 32 bits: positions Q4, u v w Q8, the reciprocal of the doubled area
  normalised to 15 bits, the 32x32→64 `mul` shifted on its two halves (a variable 64-bit
  shift is long V810 code). Clamped to ±32 texels a pixel so products with a pixel count
  stay 32-bit. Slivers and edges cut by the picture top take an out-of-line 64-bit path.
- Rows: the long edge on one side, the short edges switch at the middle vertex. u v w
  are kept **at the left pixel's centre** and stepped per row by the gradient plus the
  slope's whole columns (one d/dx more when the column carried — the carry of x's
  fraction): **no multiply per row**. Spans are short (2.5 px average in the body view),
  so the per-row work counts as much as the per-pixel.

### 8.6 Upload: only what changed, into a bank nothing reads

- After drawing, each row's **exact extent** comes from the mask (first and last set bit,
  even-aligned; `rx[j]`). Only the **union of the old and the new picture's extents** is
  cleared and uploaded, one KRAM seek per row: a third fewer words than bands of 8 rows.
- The upload goes into the bank BG1 is not reading. Two schemes, both in FE_game:
  - **hold** (battle, `mic3d`): while parity p uploads, the field IRQ shows the other
    parity's picture in both fields; p's bank is idle and writes run at the full rate;
  - **front/back per parity** (`mic3d` pages; the cube template's 4 slots, two 64K
    pictures per bank): upload into the back pictures, flip both in one vertical blank.
- **Upload while drawing the next picture.** Two RAM work frames; the program's field IRQ
  writes the last picture's rows in the vertical blank, and a "trickle" in the row
  fillers (6 instructions at the start of each triangle) writes 8-word bursts when the
  raster is in the vertical blank or above the floor. Battle: upload waits 125 → ~30
  fields per 48 pictures. A call into a tick function from each pass instead **doubled
  icache misses** and lost.
- Further measured trims: a row whose content sum (two Fletcher running sums — a rotate-
  and-xor sum collided on every one-colour row) is unchanged is not uploaded (map, a
  unit selected: 31.6 → 18 fields a picture); of a changed 64K row only the 8-word groups
  non-zero in KRAM or in the new frame are written (cutscenes 618 → 563 fields); a 64K
  picture that changes only around a few units redraws and uploads only that rectangle.
- **Console-only hazards** (emulator shows nothing): setting KRAM's write address (reg
  0x0D) while the beam reads that bank spoiled KING's fetch for the rest of the line
  (thin lines on 3D pictures) — set a run's address in a blank or continue where the last
  run ended; **KING fetches picture row 0 on line 21**: no KRAM write or address set on
  lines 20–21 (black top row on a console). Neither fix is yet confirmed on hardware.

### 8.7 V810 costs the code is laid out for (what moved the benchmark)

Battle benchmark history (48 pictures, both fighters + floor, 480i): 1089 → 487 fields.
In order of effect:

| Change | Fields (battle) |
|---|---|
| Triangle setup passes in V810 assembly, every value of a triangle in a register (the compiled C spilled most values; its edge pass with helpers was >1 KB and missed every triangle) | 766 → 676 |
| Upload in every vertical blank from the field IRQ; the trickle off floor lines' horizontal blanks (a burst begun late in an hblank waited a whole line) | 675 → 643 |
| Row fillers keep a span's u v w in registers the compiler never allocates (FE saves them in the filler; check your ABI and IRQ shims before copying), the column carry as one add, no flag stalls in the row loop | 643 → 620 |
| Outline pass: skip zero bytes, lowest-set-bit table instead of walking bits | 620 → 607 |
| Flag-neutral work between every compare and its branch in the setup and vertex passes (6121 → ~1000 stalls a field) | 595 → 580 |
| `clear_frame`'s 16 zero stores: clang had made them a `memset` call per 32 pixels → inline asm | 570 → 564 |
| Draw loop in asm, fillers entered by `jal` without prologues (they saved/restored 15 registers a triangle) | 564 → 557 |
| Vertex divide `2^24 / z` from an exact 28 KB table (two depths a halfword) | 542 → 534 |
| Rare clamp/min/max instructions moved out of line (a `cmp; bcc skip; mov` is taken nearly every time: 3 clocks vs 1) | 508 → 501 |
| No column clipping in the asm fillers (the fetch flags the few triangles that need it and the C fillers take those) | −1.6% |
| Instruction-cache layout trained on the bench's own fetch traces ([pcfx-optimize-loop]) | 895 → 824 |

Facts behind them: icache 1 KB direct-mapped (code 1 KB apart evicts itself); DRAM page
change +3 clocks (data *and* instruction refill share the page register) — so data read
together is stored together and loaded in groups, with an `__asm__("" ::: "memory")`
barrier to stop the compiler interleaving the groups; `mul` 13 clocks (here ~11–13% of
the battle's cycles, near the floor: ~35 `mul` + 4 `div` per textured triangle setup);
a conditional branch reaches ±256 bytes and **the assembler silently rewrites a farther
one as a branch round a `jr`**, taken in the common case — keep stubs within reach.

**Tried and measured slower** (do not retry without new information): two pixels per
iteration to halve page changes (spills and misses ate it); a per-triangle hidden test at
draw time as well as before setup; setup chunks of 32 or 16 (fresher mask, 715 / 727 vs
676); one light level for near-equal corners (5 triangles a picture qualify); a shade
table indexed by a sign-extended texel (the clang fork masks `ld.h` and re-extends);
a reciprocal multiply for a wall column's divide; uploading in the caller's yield too;
splitting runs at transparent gaps; merging adjacent spans (the per-pixel loop is the
cost, span setup ~1%); a tick call from every pass (icache).

Where the battle's time is after all of it: textured filler 15%, vertices 11%, the
floor's line IRQ 7%, fetch 7%, flat filler 7%, edges 7%, gradients 7%, cull 5%.

### 8.8 How every change was proven

- The C passes stay compiled as **the reference**: the host build (`pcfx/tests/
  pfxr_host.c`, `-fsanitize=address,undefined`) produces the same pixels as the console,
  and checks every drawn pixel lies inside its row's extent.
- `-DPFXR_CHECK`: the console runs C and asm setup on every chunk and counts fields that
  differ (0 over the bench's 42451 triangles). `-DBENCH_HASH` sums every bench picture's
  frame; a speed change must leave the hash unchanged. `-DF7_CHECK`, `-DRUNS_CHECK`
  likewise compare the floor and run-list asm with their C.
- `-DMIC_SNAP=frame,yaw,…`: draw one pose and stop; `g_fb` in a RAM dump must equal the
  host render byte for byte.
- A verify disc reads every uploaded word back from KRAM (map: 0 wrong of 3.07M; with
  the KRAM mask left out the same check finds 1.18M). Read-back caught bugs that
  screenshots did not.
- Benchmarks hold their scene after picture 49, so a screenshot at a fixed field
  compares two builds; profile only the fields the 48 pictures take, or the idle loop
  pollutes the profile.

## Related

[pcfx-3d-pipeline] for the verified cube that implements §8 in ~500 lines ·
[pcfx-software-3d] for budgets and what to draw · [pcfx-fixed-point] for the math ·
[pcfx-v810-profiling] to find the hot drawer · [pcfx-king-framebuffer] for the KRAM
layout and pixel packing · [pcfx-optimize-loop] for tuning placement and trained
icache layouts.
