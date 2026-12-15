---
name: pcfx-3d-pipeline
description: A verified end-to-end PC-FX software-3D pipeline in the FE_game shape - V810 fixed-point transform, back-face cull, a sub-pixel triangle raster into a RAM work frame (16bpp Y8U4V4), row-extent uploads into the KRAM bank nothing fetches, a per-field KING raster IRQ, and two display modes - 480i field-aware matched pairs (30 pairs/s) and 240p progressive (60 fps). Use when wiring any 3D renderer to the screen (work frame, upload, page/bank flip, interlace, field IRQ), or when a software-3D program renders black, combs, tears or runs slow on pcfxemu despite working on the host.
---

# The 3D pipeline template: transform -> raster to RAM -> upload -> flip

`template/` is a **verified** rotating flat-shaded cube built the way FE_game's renderer
is built ([pcfx-3d-rasterizer] §8): one face colour each, lit, in KING's 64K direct-colour
mode, at the console's full 256x480 interlaced resolution or 256x240 progressive. Button I
switches between them at run time.

| Mode | Measured (pcfxemu, `make bench`, 2400 frames) |
|---|---|
| **480i field-aware, matched pairs** (default) | **2.00 fields a pair = 30 pairs/s**: every 480-row pair is shown for exactly its two fields, the ceiling for matched pairs |
| **240p progressive** (`EXTRA=-DCUBE_PROGRESSIVE`, or button I) | **1.00 field a picture = 60 pictures/s** |

The old template (8bpp, 128x120 logical canvas scaled 2x by KING's affine registers,
drawn straight into KRAM) also ran at 60 fps, at a quarter of the 240p template's pixels
and an eighth of the 480i one's.

Read `pcfx-software-3d` (budgets) and `pcfx-3d-rasterizer` §0 and §8 (why a RAM frame)
first. This skill documents the parts that bite and the verification that caught them.

## 1. Traps that made a cube render black (or slow)

### 1a. The CG-base register takes 1024-word units, and BG0SUB must track BG0

`king_set_bat_cg_addr(KING_BG0, 0, base)` with a raw word address does NOT work for page
flipping: the KING BG0_CG register (0x21) is an **8-bit field** and the hardware multiplies
it by 1024. In pcfxemu (`mednafen/pcfx/king.c`, `cg_offset = king->BGCGAddr[n] * 1024`),
writing `0x7800` truncates to `0x00` and the flip silently always shows page 0. The
template's field IRQ writes registers 0x21 (BG0) and 0x23 (BG0SUB) with the picture's
**word address >> 10** every field:

```c
king_reg(0x21, addr >> 10);      /* BG0 CG address, 1024-word units */
king_reg(0x23, addr >> 10);      /* BG0SUB follows BG0              */
```

Its four 64K pictures sit at word 0x00000, 0x10000 (bank A) and 0x20000, 0x30000
(bank B): CG values 0x00, 0x40, 0x80, 0xC0.

### 1b. The V810 MUL high word must be read out of r30 explicitly

V810 `mul a, b` writes the **low** 32 bits to `b` and the **high** 32 bits to `r30`. A
fixed-point multiply written like this:

```c
__asm__ ("mul %2, %0" : "=r"(lo), "=r"(hi) : "r"(b), "0"(a) : "r30"); // WRONG
```

declares `hi` as an output register the asm never writes - the compiler allocates some
unrelated register and every product's top 16 bits are garbage. Result: all transforms
produce off-screen coordinates and the renderer is **black while every isolated piece
(upload, triangle fill, flip) demonstrably works**. The verified fix is:

```c
int lo, hi;
__asm__ ("mul %2, %0\n\t"
         "mov r30, %1"
         : "=r"(lo), "=&r"(hi)
         : "r"(b), "0"(a)
         : "r30");
return (int)(((unsigned)lo >> 16) | ((unsigned)hi << 16));
```

**ANTI-PATTERN — the near-miss that keeps the screen black.** A local model given this
symptom found the right line and then retyped the fix from memory, producing:

```c
    __asm__ ("mul %2, %0\n\tmov r30, %1"
             : "=r"(lo), "=r"(hi)          /* WRONG: no `&` */
             : "r"(b), "0"(a)
             : );                          /* WRONG: r30 clobber dropped */
```

That still fails, and it fails *identically* to the original bug, so the next hour goes
into disassembling the rasterizer. **Copy the block above verbatim.** Both details are
load-bearing: without `"=&r"`, the compiler may allocate `hi` to the same register as
input `b`, so `mul` destroys `b` before it is read; without the `"r30"` clobber, it
believes r30 still holds whatever it put there. (The V810 LLVM fork emits the native
widening `mul` for `(int64_t)a * b`; the old v810-gcc called `__muldi3`. The template keeps
the asm: it is exact on both and is what the eval case tests.)

### 1c. clang turns a zero-fill loop into a `memset` call

`while (p < q) *p++ = 0;` became a call to libgamefx's `memset`, which stores **one byte
at a time**. In the first build of this template it was the hottest code of the
program (20.9M `st.b`) and held 480i at 3.3 fields a pair; with the loop kept as 32-bit
stores (an empty `__asm__ volatile ("" : "+r"(p))` in the body stops the loop-idiom
pass) the same program runs at 2.00. FE_game hit the same in its `clear_frame` (a
`memset` call per 32 pixels, 570 → 564 fields). After any change to a clear or copy loop,
check: `llvm-objdump -d cube3d.elf | grep -E 'jal.*<_mem'` must print nothing.

### 1d. Y = 0 is transparent in 64K mode

A lit colour whose Y reaches 0 shows the backdrop, not black. The template clamps the
shaded Y to ≥ 1 and keeps the work frame at 0 wherever nothing is drawn — that is also
how the upload knows what to erase.

## 2. How the template is organised

- `src/cube3d.c` - everything. The top half (transform, project, cull, raster into the
  RAM frame, row extents) is plain C99 and builds on the host under `HOST_TEST` with no
  PC-FX headers; the bottom half (`#ifndef HOST_TEST`) is the hardware: field IRQ,
  uploads, flips, `main`. `g_rendered_frames` and `g_fields` are the on-target counters.
- `hosttest.c` - the host oracle (`make hosttest`, expect `PASS (`):
  every face's screen visibility against geometry over 256 poses; the work frame against
  an independent point-in-quad test at every frame-row centre (mismatches allowed only
  within 8/256 px of an edge: measured worst 1.08/256, no holes inside faces); every
  drawn pixel inside its row's extent; the 240p picture equal to the pair's even rows.
  Writes `cube_pair.ppm` (the 256x480 frame's Y).
- `tools/gen_sin.py` - bakes `src/sin_table.h`. `tools/bench.py` - fields per picture
  from `pcfx-headless --ram-csv` (`make bench`).
- `make cd` builds `cube3d.cue` with the shared mixed-mode rules (MODE1=1 selects 2048).

### The frame, step by step

1. **Transform** (Q16.16, BAM angles, one matrix), **project** to Q8 screen coordinates
   (sub-pixel vertices; one 32-bit divide per axis per vertex), near-plane reject.
2. **Cull** by the sign of the projected area. A convex mesh after culling has no
   overlap: no sort, no coverage mask (FE_game's general renderer has both).
3. **Clear** the RAM frame over the last picture's row extents (plain RAM, cheap).
4. **Raster** every face as two triangles into the 256x480 frame: frame row j sampled at
   picture y = (j + 1) / 2 (Q8 centre `j * 128 + 128`), so one raster gives both fields'
   pictures; 240p draws only the even rows (`pm = 1, pv = 0`). Spans store two pixels a
   word; each span widens its row's extent `g_rx[j]`.
5. **Upload** per picture row the union of what the KRAM slot holds (`g_kx`) and what the
   frame holds, one seek per changed row, into a slot that is not shown.
6. **Flip**: the main loop posts the new slots; the field IRQ applies them in vertical
   blank. 480i flips wait for an even field, so a pair is shown even field first.

### KRAM and the field IRQ

Four 256x256 64K pictures: slot (bank, buf) at `bank * 0x20000 + buf * 0x10000`. In 480i
the even picture of a pair goes to bank A, the odd to bank B, front/back by `buf`; in
240p the two banks are the two buffers. The microprogram's slots 0..7 read bank A and
8..15 bank B; the IRQ puts `KING_CODE_BG0_CG_0..7` in the 8 slots of the shown
picture's bank and NOPs in the other 8, then sets 0x21/0x23. Writes into the **other**
bank run at the idle rate.

In 480i the back picture of the *shown* bank shares its bank with the front one, so one
of a pair's two uploads always happens while its bank is fetched (each word waits for
KING). The template uploads the bank the current field does not fetch first. Measured in
pcfxemu: writing the second straight through (2.90 fields a pair before the `memset` fix)
beats waiting for its free field (3.12). **On a console a fetched-bank word costs more
than the emulator charges** (lab: ~2.3 us vs the model's ~1.6 us), so
`EXTRA=-DCUBE_WAIT_FREE_BANK` is the variant to time on hardware. FE_game's other answer
is the **hold** scheme: while parity p uploads, show the other parity in both fields
([pcfx-3d-rasterizer] §8.6).

## 3. Field-aware display: what to know

- TETSU `TETSU_LINES_INTERLACED` for 480i, `TETSU_LINES_262` for 240p; KING BG0 only
  (`tetsu_set_video_mode(..., 0, 0, 1, 0, 0, 0, 0)`).
- `tetsu_get_field()` (TETSU status bit 14) read in vertical blank is the field about to
  be scanned; 1 = the odd field, **half a row lower** (pcfxemu ≥ 9802a2d, Mednafen; not
  checked on a console). If your 480i edges show every line pair swapped, the emulator
  or your parity convention disagrees.
- **Screenshot 480i at even frame counts.** pcfx-headless weaves its last two fields.
  Because a pair flips before an even field, odd frame counts weave the odd field of
  one pair with the even field of the next (the edges alternate by one pose step); even
  counts are clean. Check a 480i edge row by row: a clean frame's left edge steps
  monotonically down the 480 rows.
- **Matched pairs vs independent fields**: a pair drawn from one pose never combs; two
  parities from two instants double the picture rate but comb while the model moves
  (FE_game measured it visibly at ~34 fields a picture).

## 4. Verification workflow (what actually caught the bugs)

1. **Host test first.** The cube transform/winding/culling/raster is C and is validated
   on x86 (`make hosttest`). It caught the face-winding bug immediately and checks the
   raster against point-in-quad.
2. **Verify winding in BAM, not degrees.** This engine's angles are BAM (1024 = full
   turn), not degrees - a "yaw = 90" test is actually 32.19 turns. `mat_rot_y(bam)` maps
   +x -> (c, 0, -s) and +z -> (s, 0, c); `mat_rot_x(bam)` maps +y -> (0, c, s). The
   template projects with **y up in the model and down on the screen** (`y = CY -
   ...`), so an outward face is **clockwise on the screen** and has a positive cross
   product. The hosttest oracle (rotated outward axis dotted with the face centre's view
   coordinates < 0) checks the screen test against geometry at every pose; with a wrong
   winding it reports mismatches and fails.
3. **The screen-space cross sign is not the 3D visibility sign** in general: when a face's
   centroid passes behind the camera, projection inverts the cross while the 3D normal
   still faces the camera. Hand-deriving windings "on paper" produces wrong tables;
   always verify against the oracle. The verified face table:

   ```c
   static const int cube_faces[6][4] = {
       { 4, 5, 6, 7 },   /* +z */
       { 0, 3, 2, 1 },   /* -z */
       { 0, 4, 7, 3 },   /* -x */
       { 1, 2, 6, 5 },   /* +x */
       { 3, 7, 6, 2 },   /* +y */
       { 0, 1, 5, 4 },   /* -y */
   };
   ```

   With the eye level with the cube's centre at distance 3, small pitches show a single
   face: that is geometry, not a culling bug (the oracle agrees; 91 of 256 poses).
4. **Measure the rate with the program's own counters**, not screenshots: `make bench`
   logs `g_fields` (incremented by the field IRQ) and `g_rendered_frames` every field
   with `--ram-csv`, skips boot, and prints fields per picture. It needs no save state and
   is independent of the variable BIOS boot time.
5. **Profile before guessing** (`make prof`). Map hot 32-byte buckets to functions with
   `llvm-nm -n` *and* `llvm-objdump -d`: a bucket is attributed to the symbol before it,
   so the template's `memset` showed up as `contrlr_port_write_data` until disassembled.
   The KING section's "KRAM write bank A/B" line counts **KRAM pages** (address bit 31),
   not banks (bit 17): a program that writes both banks of page 0 shows everything as
   "bank A".
6. **Bisect the pipeline on-target with static draws** when the emulator shows black:
   a pattern written once into one slot with the IRQ off (KRAM path + display init),
   then the field IRQ on (flip path), then one literal triangle through the work frame
   and upload, then the transform.
7. **Read back KRAM** (`king_set_kram_read` + `king_kram_read` into RAM, then `--dump
   ram`) to separate "not drawn" from "drawn but not displayed". FE_game's verify disc
   reads every uploaded word back; it found errors screenshots did not.
8. **Instrument the emulator when stuck.** A one-line `printf` in `king.c` `case 0x21`
   shows whether the flip values reach the register.

## 5. Measured profile (pcfxemu profiler, 480i, 2400 frames incl. boot)

| Metric | Value |
|---|---|
| Rate | 2.00 fields a pair (30 pairs/s, the matched-pair ceiling); 240p 1.00 |
| KRAM data writes | 6,782 words a field (the uploads: two pictures per pair) |
| Posted-latch waits | 42.8k clocks a field (12%): the uploads into a fetched bank |
| Flag-use stalls | 14.5% of the cycles (C code, unscheduled: headroom) |
| icache | 497 misses a field |
| `memset` calls | 0 (see §1c) |

The cube is far below the CPU's limit; the rate is set by the flip (one pair per two
fields). Use the template's structure for a heavier scene, and the hot paths of
[pcfx-3d-rasterizer] §8 when the raster becomes the cost.

## 6. Emulator and build facts used here

- KING register access: 16-bit register index via port `0x600`, 16-bit data via `0x604`.
  KRAM write address is register 0x0D (`out.w` of address | increment << 18), KRAM data
  0x0E. In pcfxemu, `KING_Write16` uses bit 2 of the port address to distinguish AR
  write (`0x600`) from data write (`0x604`).
- Reading port 0x600 returns KING's status and the current register select and
  acknowledges the raster IRQ; status bit 0x800 is the raster cause. Restore the select
  (`ar & 0x7F`) before leaving any handler.
- Build hygiene: `make cd 2>&1 | tail -1 && <emulator>` hides a failed build (the
  pipeline's exit code is tail's) and runs a stale disc. Check `make`'s exit status
  separately before trusting a screenshot, and delete objects after changing `EXTRA`
  (make does not track flags).

## 7. Cross-references

- The renderer this template is a small copy of: `pcfx-3d-rasterizer` §8
- Budgets and levers: `pcfx-software-3d`
- KRAM layout and pixel formats: `pcfx-king-framebuffer`, `pcfx-2d-picture`
- Fixed point and divide avoidance: `pcfx-fixed-point`
- Profiling: `pcfx-v810-profiling`, `pcfx-v810-performance`
- Screenshots and the ~1200-frame boot delay: `pcfx-emulator-testing`
