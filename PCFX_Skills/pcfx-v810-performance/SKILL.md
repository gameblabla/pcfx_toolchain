---
name: pcfx-v810-performance
description: Optimizing V810 code on PC-FX - instruction cycle costs, the 1 KB direct-mapped icache, the 2 KiB DRAM page penalty, real-hardware KING KRAM write backpressure, load issue, load-address and flag-ready waits, fixed-point math, and the catalogue of optimizations measured to work or fail in this workspace. Read this BEFORE any performance work, and when writing hot loops, hand assembly, or choosing types.
---

# V810 performance

Read this **before** optimizing anything. It contains measured results — including
failures — from raycaster, textured-scene, character, and Doom workloads. Re-running a
known failure is the most common waste of effort here.

**Caveat: the opcode cycle numbers below are the emulator's CPU model.** They describe
the cost charged by the profiler, not the complete retail-hardware cost of every device
access. In particular, KING can hold the CPU while a KRAM write drains; see §2.1.
Optimizations tuned to a ±1-cycle CPU-model detail are emulator-tuned until measured on
hardware.

## 1. The machine

- **V810 @ 21.477 MHz** — 21,477 cycles ≈ 1 ms. 32-bit RISC, 32 GPRs.
- **No branch predictor. No data cache.**
- **1 KB direct-mapped icache**, 128 lines × 8 bytes, tag = `addr >> 10`. Any two code
  addresses exactly 1 KB apart **conflict**.
- **2 MB main RAM**, code and heap share it.
- Registers: `r0`=zero, `r1`=asm temp, `r3`=sp, `r4`=gp, `r31`=lp,
  **`r30` = high 32 bits of the widening `mul`**.
- ABI (probed): **r6–r9 args, r6–r19 caller-saved, r20–r29 + fp callee-saved.** Hand asm
  that scratches r20+ without saving is a bug — this caused two real crashes here.

## 2. Instruction costs

| Instruction | Cycles | Notes |
|---|---|---|
| ALU reg/imm5 | 1 | |
| `ld.b/h/w` | 1 **+ penalty** | +2 after a non-load; +1 after another load; **+0 after mul/div**; + base-register wait (below) |
| `st.b/h/w` | 1 | +1 after any store (any width); posted, two-deep queue |
| `in.b/h/w` | 3 | **I/O bus only** — `in.*` from main RAM returns 0 |
| `out.b/out.h` | 1 | +1 if previous op was an `out` |
| `out.w` | 1 | **+3** if previous was an `out` — no 32-bit I/O write exists |
| conditional branch | 3 taken / 1 not taken | **waits for flags**: up to 2 clk after an ALU op, 3 after a shift/mul |
| `jmp/jr/jal/br` | 3 | 1 if it starts the clock a divide ends |
| `mul/mulu` | 13 | 32×32→64, high half in **r30** |
| `div` / `divu` | 39 / 37 | no early-out; `div` by ±1 is 12 |

Numbers are pcfxemu's console-fitted model (`vendor/pcfxemu`, = DoomPCFX/pcfxemu 287b8c1);
[pcfx-v810-cpu-model] §5–§7 has the sources.

**Flag-ready wait:** a conditional branch (and `STSR` PSW, 1 clk less) waits until the
flags are ready: **2 clk after an ALU flag writer ends, 3 after a shift or `mul`**. `SETF`
does not wait. `cmp; bcc` pays 2; `cmp; nop; bcc` pays 1 — the same total, so a filler
`nop` gains nothing. Fill those 2–3 clk with *useful* flag-neutral work (the next load, an
address, a store) and the wait is free. Console-fitted (hwtest4 p3, 2026-12-12); this
replaces the older "+2 only right after the writer" rule.

**Load address wait:** a load whose **base register** was written by the last two
instructions waits until 3 clk after an ALU write, 4 after a load (`ld.w 0[r20],r13;
ld.w 0[r13]` 8.3 clk on the console). Pointer chains pay it per link: make the next
address early. Register-register data dependencies (a loaded value used by the next ALU
op) do **not** stall; don't space those.

**Load clustering:** loads back-to-back pay +1 each instead of +2, and a load right after
a `mul`/`div` pays no issue penalty. A load right behind a store waits for the posted
write plus 2 clk: group stores, group loads.

### 2.1 Retail-hardware KING KRAM write backpressure

The V810 instruction cost for `out.h` is not the full cost of a write to KING's KRAM
data register. A standalone probe on a retail console measured cached, dense 16-bit
`out.h` streams to KRAM banks A and B, with display work idle, at **530–533 ns/write**
(about **11.4 V810 clocks** at 21.477 MHz). It used 4,096, 16,384 and 30,720 writes,
three trials per count, a NOP-paired timer baseline, and checked the written words and
guard words. The timed kernels were from build `7C1038B50E`; the supplied prompt-only
rebuild has the same timed kernels but was not itself rerun on the console. See
`findings/king_write_test_20261014/README.md` and
`findings/king_write_test_20261014/probes/king_write.c` for the protocol; the summary
and broader timing notes are in `findings/hardware_results.txt`.

| Target/workload | Dense | Spaced result | Scope |
|---|---:|---:|---|
| KRAM bank A, idle | 530–533 ns/write | 344–346 ns/write with 4 NOPs | Direct probe; spaced value excludes the spacer cycles |
| KRAM bank B, idle | 531–532 ns/write | Not measured | Direct probe |
| VCE R00 | 199–204 ns/write | 89–97 ns/write with 8 NOPs | Separate hardware note; its protocol is not in the supplied KING probe |

Do not compare the VCE row as though it were a KRAM timing result or treat its NOP
spacing as a throughput gain; port and device behavior differ, and the spacer-cycle
accounting for that separate note is not supplied.

The observed behavior is consistent with a one-word KING input latch: a write is posted
while the CPU continues, but a following write waits if that word has not drained. The
probe did not capture the READY edge, so treat that latch timing as an interpretation of
the measured service cost, not an exact signal trace.

The same probe put four explicit NOPs between writes to bank A and reported a corrected
`out.h` service cost of **344–346 ns/write** (about **7.4 clocks**, excluding those four
NOPs). This is evidence that spacing lets KING drain a pending word before the next
write blocks the CPU. It is **not** a throughput win from adding NOPs: the four NOPs
still take four CPU clocks each iteration. Schedule useful independent arithmetic,
address generation, or loads in that interval instead, and measure the complete loop on
the target. The spaced bank-B case was not measured. A separate note estimates KRAM
reads at 4–6 clocks, but the supplied probe directly measures writes only; treat that
read estimate as preliminary.

At the dense measured rate, merely clearing a 30,720-word 256×240 8bpp page costs about
**16.3–16.4 ms** of per-word service time, before loop/setup work. That is nearly a
60 Hz field. Minimize KRAM output words, avoid full-page clears, and use work between
stores where the data dependencies allow it.

Emulator model (`vendor/pcfxemu` `mednafen/pcfx/king.c`, 2026-12): a KRAM write holds the latch **12 clk** with no BG
fetch on its bank (fitted to the FE_game KRAM lab, 566 ns dense in the vertical blank, 2026-11-29; older notes and builds
said ~16), longer while the BGs fetch from that bank; the I/O write queue is two deep, so the CPU stalls at the write two
behind. The idle-bank probe above measured 11.4 clk; the two agree within the probes' spread. "16 clk a write" is the old
emulator value, not a measurement. `tools/v810sim` replays a trace with `--latch N` to show what a different latch would
cost (pcfx_xeno roam, one picture: 16 clk +1.2%, 11 clk -0.3% against the recorded ~12). For the base-register waits it
reports `ld-addr` per function and `--no-agen` as the upper bound for scheduling them away (skill pcfx-v810-profiling §8). A note also reports `3dtankdemo` at 18–19 fps on
hardware vs about 60 in Mednafen; its setup is not documented well enough to use as a general
benchmark, and the notes do not isolate KRAM writes as the cause of that gap. It is a
reason to measure KRAM-output-heavy renderers on hardware rather than trust emulator
frame rate alone.

#### KING microprogram: space free CPU slots apart

When the CPU must write to the **same KRAM bank** that the display is actively fetching,
do not bunch the display's fetch slots at the start of the 8-slot bank group (e.g., slots
`0..5` used, `6..7` free). In Rusty's `disp.c` (`king_fetch`), six reads (BG0 ×4 + BG1 ×2)
leave two free slots per 8-slot bank group; spacing them apart as slots **3 and 7**
instead of **6 and 7** cut the measured emulator interval for writing into the active bank
from one word every **32 clocks** to **16 clocks** (about twice as often):

```c
/* Each plane's reads stay in ascending order (HuC6272 manual 3.6.7 4)(A)),
   with the two free slots spaced maximally apart (3 and 7). */
static const u16 SLOTS[8] = {
    KING_CODE_BG0_CG_0, KING_CODE_BG0_CG_1, KING_CODE_BG0_CG_2, KING_CODE_NOP,
    KING_CODE_BG0_CG_3, KING_CODE_BG1_CG_0, KING_CODE_BG1_CG_1, KING_CODE_NOP
};
for (i = 0; i < 16; i++)
    micro[i] = (i >> 3 == bank) ? SLOTS[i & 7] : KING_CODE_NOP;
```

Always keep each plane's reads in ascending order (`CG_0`, `CG_1`, `CG_2`, `CG_3`), per
the HuC6272 manual §3.6.7 4)(A). This relies on the emulator's slot timing; verify on
retail hardware as well.

#### Writes while the display fetches (console lab, FE_game)

The idle-bank figure above is the best case. A KRAM write waits while the BGs fetch
from **its bank** (word address bit 17; the other bank is unaffected). FE_game's KRAM lab
disc (`make -C pcfx lab`, photographed on a console, `hw_results/`) measured a word
written in the active display at:

| Layout of the bank written | ns a word (console) | pcfxemu model |
|---|---:|---:|
| 64K BG1 (all 8 fetch slots of the bank) | **2289** | ~1560 |
| 256-colour BG1 (4 of 8 slots) | **698** | ~600 |
| Vertical blank | **566** | ~376 |

StarSoldier3D's DIAG7 photos (0/1/2/4/8 busy slots: 567/599/698/715/2545 ns; these photos
read ~1.5x slow overall) agree on the shape: **half the slots cost almost nothing, all
eight is what hurts**. Consequences: write a picture into a bank no BG reads (show the
other one meanwhile), upload in blanking, and draw straight into KRAM only under a
≤4-slot layout ([pcfx-3d-rasterizer] §0). Setting the KRAM write address (reg 0x0D)
while the beam reads that bank spoiled KING's fetch for the rest of the line on a console
(emulator: nothing), and KING fetches picture row 0 on line 21 — keep KRAM writes and
address sets off lines 20–21 (FE_game fixes; not yet confirmed on hardware).

**Scale check:** 1 ms ≈ 21,500 cycles. Saving one cycle per wall column (~600–900/frame)
is ~0.04 ms/frame — **invisible**. Only per-pixel work (10–25k pixels/frame), KRAM
output traffic on hardware, and per-call overhead on 1000+ calls/frame move the needle.

## 3. The 1 KB icache is the dominant lever

- A hot loop **larger than 1 KB evicts itself every iteration**. Shrinking doom-pcfx's
  Duff-device drawers from 16× to 8× so they fit was **+12.9% fps**. 4× measured identical
  to 8× — once it fits, fewer branches wins.
- **Preload the next cell's pointer before KRAM writes, and skip unchanged runs by byte.**
  In Rusty's `scenery.c` (`king_column` / `king_eight_next`), load `c[1]` inside the
  same asm block as the 8 `ld.h` loads for the current cell so the next cell's address
  is ready before KING drains, and drive each contiguous run with a tight
  `do { ... } while (need & 1)` loop (no `going`/`have_pre` flags inside the run):

  ```c
  /* Load 8 words of cell s AND the next cell pointer c[1] before writing. */
  static inline const u16 *king_eight_next(const u16 *s, const u16 *const *c) {
      u32 a, b, d, e, f, g, h, i;
      const u16 *next;
      __asm__ volatile (
          "ld.h 0[%9], %0\n\tld.h 12[%9], %1\n\tld.h 24[%9], %2\n\tld.h 36[%9], %3\n\t"
          "ld.h 48[%9], %4\n\tld.h 60[%9], %5\n\tld.h 72[%9], %6\n\tld.h 84[%9], %7\n\t"
          "ld.w 4[%10], %8\n\t"
          "out.h %0, 0x604[r0]\n\tout.h %1, 0x604[r0]\n\tout.h %2, 0x604[r0]\n\tout.h %3, 0x604[r0]\n\t"
          "out.h %4, 0x604[r0]\n\tout.h %5, 0x604[r0]\n\tout.h %6, 0x604[r0]\n\tout.h %7, 0x604[r0]"
          : "=&r"(a), "=&r"(b), "=&r"(d), "=&r"(e), "=&r"(f), "=&r"(g), "=&r"(h), "=&r"(i), "=&r"(next)
          : "r"(s), "r"(c) : "memory");
      return next;
  }
  /* Size cells[] as VIEW_ROWS + 1 so c[1] is always safe to read. */
  while (need) {
      while (!(need & 0xFF)) { need >>= 8; c += 8; at += 64 * KROW; }
      while (!(need & 1))    { need >>= 1; c++;    at += 8 * KROW; }
      king_at(at);
      s = *c;
      do { s = king_eight_next(s + off, c); c++; need >>= 1; at += 8 * KROW; } while (need & 1);
  }
  ```

  Pair this with a `want`-masked `column_cells()` that also skips 8 zero bits at a time
  (`if (!(want & 0xFF)) { want >>= 8; bit <<= 8; i += 8; continue; }`), and early-return
  when `wanted` or `rows` is zero.
- **Split large multi-stage loops so each phase fits the 1 KB icache.**
  In Rusty, `scenery_fill` (5.5 KB total, spending 39% of its time waiting on instruction
  fetches) and `sprites` were split into separate loops (`plan_rows`, `plan_made`,
  `fill_rows`; `jobs`, `sprites_between`) so each loop owns the 1 KB cache. One loop
  calling the other took ~1.5× as long.
- **Avoid discarding whole KING pictures on minor layout/scroll changes.**
  In Rusty stage 7, `windows_new()` and `bands_rows()` threw away and redrew entire
  KING pictures (~500 display lines) whenever a scrolling band count or boundary shifted
  by a row; keeping and merging the unchanged rows eliminated those frame-drop bursts.
- **Batch `out.h` writes across independent chips.** When writing both VDC-A (`0x404`) and
  VDC-B (`0x504`), alternating writes with 32-bit `ld.w` loads avoids stalling on each
  chip back to back ([pcfx-vdc-tiles-sprites] §2).
- **A hot loop that aliases its caller/callee cache indices** evicts itself on every call.
  doom-pcfx places hot routines at explicit linker offsets to control this.
- **±3% layout noise floor**: ANY code change anywhere reshuffles icache conflicts and
  moves fps by up to ±3% (±2 ms/frame). **A predicted win under ~1 ms/frame is
  unmeasurable and unshippable on its own.** This killed a drawer-inlining experiment
  (predicted +0.4 ms, measured −2.3 ms from displacement).

## 4. The 2 KiB DRAM page is a scheduling constraint

Main RAM charges **+3 cycles whenever an access leaves the open 2 KiB page**, and there is
**one** page register shared by data accesses *and* instruction-cache refills.

The classic `colormap[texture[texel]]` pattern flips the page **twice per pixel** (+6
cycles/pixel) when the texture and colormap live in different pages. The fix that worked:
**batch 4 pixels** — four texel addresses, four clustered `ld.b`, four colormap addresses,
four clustered `ld.h` — giving **2 page changes per 4 pixels instead of 8**. Measured:
doom-pcfx planes 20.1 → 16.5 ms/frame, whole frame 65.2 → 61.4 ms, byte-identical output.
**The compiler will not do this for you.**

A detailed software-3D profile measured DRAM page penalties at **24.96% of all field
cycles** — larger than its icache miss cost. If you are slow and don't know why, check
this first.

Corollary: an icache miss inside a pixel loop costs more than its +2 refill, because the
refill also steals the open data page.

## 5. Codegen guidance

- **Types**: `ld.b`/`ld.h` **sign-extend**; `unsigned char`/`unsigned short` reads cost an
  extra `andi`. Use `int32_t`/`uint32_t` locals in hot loops and pre-widen tables.
- **No 64-bit division, no `double`, no `float` in hot code.** Current clang emits the
  widening `mul` + `r30` for `(int64_t)a*b` and `>> 32` of it (the old GCC called
  `__muldi3`; code written for it uses an inline-asm `mul_hi`, still correct). 64-bit
  division and `double` still become runtime helpers that drag code into the image; the
  FPU (`float`) is slow ([pcfx-fixed-point] §1). Check `llvm-objdump` of hot functions.
- **Globals cost `movhi`+`ld`** (unless within the small-data window, `-mllvm
  -v810-sda-threshold`), and the load pays the +2 penalty. The compiler hoists them into
  registers until register pressure runs out.
- **Big `static`/`.bss` arrays are dangerous** — the linker can place them across the
  `__gp` window where libc globals live, corrupting them (a real hang). Big buffers go on
  the heap.
- **Inline tiny hot helpers.** A compiler may leave one-instruction KRAM primitives out
  of line — a `jal` around a single `out.h` (seen with the old GCC at -O2). Audit with
  `llvm-objdump -d`; fix with `static inline __attribute__((always_inline))`.
- **For retail hardware, schedule useful independent work between KRAM `out.h` stores.**
  The emulator's consecutive-OUT penalty is only the CPU-model part of the cost. Do not
  insert literal NOPs as a speedup; they can expose the same interval without doing
  useful work. Preserve clustered DRAM loads and verify the complete output loop on the
  target ([pcfx-king-framebuffer] §5).
- **Mixed optimization levels work**: compile cold files with `-Os` and hot files with `-O2`
  (per-file flags; clang ignores GCC's `#pragma GCC optimize`). Measured with the old GCC:
  `-Os` plus `-O2` islands beat whole-file `-O2` (which lost icache fit).
- Keep hot branch targets 4-byte aligned. Bottom-tested `do/while` loops are slightly cheaper.

- **Immediate operands are not all the same width.** `ADD imm5,reg` is signed -16..15;
  GNU `as` may silently truncate a larger constant. `add 24,r20` became `add -8,r20`
  and corrupted a production face walker. Use `ADDI imm16,src,dst` for larger constants,
  disassemble the object, and audit source immediates.
- Compilers may synthesize `memcpy` from block-scope compound-literal arrays (seen with
  the old GCC). Prefer file-scope `static const` lookup tables and audit the linked symbols.
- **clang (V810 LLVM) turns zero-fill and copy loops into `memset`/`memcpy` calls**, and
  libgamefx's `memset` stores a byte at a time. FE_game's `clear_frame` (16 zero stores →
  a `memset` call per 32 pixels: 570 → 564 battle fields once inline asm) and the cube
  template's frame clear (the hottest code of the program until fixed: 3.3 → 2.0 fields a
  pair) both hit it. Keep word stores with an empty `__asm__ volatile ("" : "+r"(p))` in
  the loop body, or write the loop in asm; audit with
  `llvm-objdump -d x.elf | grep -E 'jal.*<_mem'`.
- **`cmp`'s immediate is 5 bits, signed: `cmp 16, r` assembles as `cmp -16, r` without a
  warning** (FE_game). Same trap as `add imm5` above; use a register or `movea` first.
- **A conditional branch reaches ±256 bytes.** A farther target is silently rewritten by
  the assembler as a branch round a `jr` — taken in the common case. Keep rare paths in
  stubs within reach, or put the common path on the fall-through.
- **`div` leaves its remainder in r30** (as `mul` leaves its high word): a value hand-
  scheduled into r30 above a `div` is lost. `mul` gives the full signed 64-bit product
  (high word in r30), so `(int64_t)a * b >> 35` is one `mul`, not three (FE_game's floor:
  12 → 8 multiplies a row).
- **A taken branch costs 3, a not-taken 1.** A clamp written `cmp; bcc skip; mov` is
  taken nearly every time; move the rare instruction out of line so the common path
  falls through (FE_game 508 → 501 fields over the passes).
- **Flag-neutral instructions** that can fill a compare–branch slot: loads, stores,
  `mov`, `movea`, `movhi`, `out`. `add`, `addi`, `or`, `shl` … all write flags. Store a
  clamped value in the clamp test's slot (the rare path stores again).
- clang may spread loads the source wrote grouped; `__asm__ __volatile__("" ::: "memory")`
  between groups keeps one DRAM page's loads together (FE_game `PFXR_ORDER`). Locals
  read after it must already be in registers.

## 6. Measured catalogue

### Worked

| Change | Result |
|---|---|
| 8× Duff unroll so the drawer fits icache | **+12.9%** |
| `FixedMul` via widening `mul`+r30 asm | −9,912 B .text |
| `FixedDiv` via 2 hardware `divu` | −2,380 B, kills `__divdi3` |
| DRAM-page-clustered 4-pixel span kernel | planes 20.1→16.5 ms/frame |
| Purge float + 64-bit libcalls | ~1.7 KB RAM back |
| `always_inline` KRAM write primitives | per-pixel `jal` pair → bare `out.h` |
| 16-bit pre-doubled colormap | ~4 instructions/pixel off both drawers |
| Pre-lit flat/wall caches (heap, size-gated) | E1M1 +13% |
| Pre-converting all palettes out of the frame loop | killed ~8 ms/frame + 114–156 ms freezes |
| Icache placement of hot loops at tuned offsets | +4% |
| Timer-IRQ ms clock instead of polled vblank | fixed slow-motion under load |
| Raycaster: split wall casting, single ray-cast state block | 37.6 → 60 fps |
| Textured 3D scene: quad-pixel sampler batching stores | 8.6 → 10.1 fps |
| Character: exact 128-pose native output stream | 3.017 → **30.117 FPS**; DRAM 46,447 → 23,996 cyc/field; i-cache 4,502 → 132 misses/field |
| FE_game 16bpp renderer: near to far + coverage mask, one 480-row frame, asm row fillers, row extents (character, 480i pairs) | 9.2 → **6.6 fields a picture** (body view) |
| FE_game battle: triangle setup passes in V810 asm, every triangle value in registers | 766 → 676 fields (−12%) |
| FE_game battle: whole 2026-11-28..30 rounds (upload overlap, flag stalls, asm passes, tables, icache layouts) | 1089 → **487 fields** for 48 pictures |
| FE_game: icache layout trained on fetch traces (per-function offset mod 1 KB) | battle 895 → 824, map 917 → 843, cutscene 882 → 816 |
| FE_game: vertex divide from an exact 28 KB reciprocal table | 542 → 534 |
| FE_game map: unchanged rows not uploaded (per-row Fletcher sums) | 31.6 → 18 fields a picture |
| FE_game map: tactics BG1 in 256 colours (4 fetch slots) instead of 64K | 814 → 721 fields |
| Cube template: frame clear kept as word stores, not a clang `memset` call | 3.3 → 2.0 fields a pair |
| Rusty (2D mixed KING+VDC, all 10 stages, emulator): space KING microprogram free slots (3 & 7 vs 6 & 7), `king_eight_next` pointer preload + byte-skipping bitmask, split `scenery_fill`/`sprites` loops for 1 KB icache, exclude busy-wait loops from `icache.sh` traces | 273 → **189 late steps** (of 170,901); **113.6 → 100.0** lines/step; steps >200 lines 9,171 → **2,732**; 59.91 → **59.94 fps** avg |

### Failed — do not retry without new information

| Attempt | Outcome |
|---|---|
| **`out.w` KRAM batching** | net **worse** (+3 I/O penalty + pack cost) |
| Hand-scheduled asm drawers | naive −0.8%; clustered version exactly **ties** GCC |
| 16× Duff / whole-file `-Os` / whole-file `-O2` | icache overflow or worse codegen |
| `always_inline` the dense column drawers into their caller | 16.66 → 16.05 fps (layout displacement) |
| Static `.bss` for big caches | gp-window corruption, hang |
| Undersized pre-lit caches (32-slot) | **4.5× slower** (re-bake storm) — cache must cover the working set or be disabled |
| SH2/RISC micro-idioms (`x!=-1`→`x>=0`) | zero benefit; imm5 covers both |
| Per-call `itu_ticks()` in hot loops | it's an I/O read; distorts what it measures |
| Coarser light quantization | +0.6 fps but visibly worse — rejected on quality |
| Out-of-range `ADD imm5` face stride | appeared faster, but `add 24` encoded as −8 and corrupted geometry |
| FE_game: two pixels per iteration to halve DRAM page changes | slower: spills and misses ate the gain |
| FE_game: a tick/upload call from every triangle pass | doubled icache misses; lost more than the writes saved |
| FE_game: setup chunks of 32 or 16 triangles (fresher hidden-triangle mask) | 715 / 727 vs 676 with 64 |
| FE_game: the bone dot products' multiply-saving identity in C | fewer products, but unrolled code outgrew 1 KB (misses 37 → 118 a field): no gain; the same in asm gained (515 → 509) |
| FE_game: drawing a 64K picture straight into KRAM (Doom's way) | 3.6x a RAM store per pixel under a 64K BG + rotated floor (both banks fetched) |
| FE_game: a retrained icache layout accepted unseen | can be ~1% slower than the old one: bench both |

### Open leads

- **Smaller viewport / fewer output pixels** — a proven lever only when the design
  allows it. The full-character contract requires native 256×240, so it was rejected.
  The accepted alternative is the exact finite-pose output stream in
  [pcfx-character-8bpp]: all 128 native indexed poses match the full-geometry baseline,
  while the release measures 30.117 presented FPS. Use this only for deterministic,
  enumerable visible states; it is not a general replacement for a live 3D renderer.
- **4bpp dual-BG mode** — deferred and unvalidated. Do not revive it in the current
  8bpp character renderer unless a separately scoped experiment is requested.
- RAINBOW RLE mode for large flat spans. Needs a feasibility spike.

## 7. Method

1. **Profile first** — `PROFILE=1` build, `v810_prof_symbols.py --sort cycles|misses`.
   See [pcfx-emulator-testing].
2. **Attack the biggest structural cost**, usually pixel count, DRAM pages, or icache in
   the emulator profile; for retail hardware, also measure and budget KING output traffic
   (§2.1) — not individual instructions.
3. **A/B with `make clean` between builds**, same input, compare counter deltas.
4. **Reject anything inside ±3%** as noise.
5. **Gate on correctness**: freeze the game state and compare native buffers. For a
   finite pose set, compare every state byte-for-byte; screenshots alone are insufficient.
6. Record the result — including failures — in the project's docs or commit message.
   That is why the table above exists.

## Related

[pcfx-emulator-testing] for the profiler · [pcfx-software-3d] for 3D-specific budget ·
[pcfx-king-framebuffer] for the blit. Deepest bundled sources: `vendor/doompcfx/platform/`
and `tools/large-game/doom/`.
