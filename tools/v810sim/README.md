# Cycle-trace replay (`v810sim`): KING write stalls, fetch, flag stalls, DRAM pages

`ktrace.sh` records every instruction a PC-FX program runs over a few fields with the cycles pcfxemu charged it. It uses a
profiler build of pcfxemu with `V810_KTRACE_OUT` (pcfxemu commit 317f2c6, `docs/v810-ktrace.md`). `v810sim.c` replays the
trace offline with the same state machines as the emulator: the 1 KB icache, the one open 2 KB DRAM page, cache-off
fetch, and KING's two-deep I/O write queue with the KRAM write latch. It answers three questions:

1. **Where do the cycles go?** The replay first reproduces the emulator's clock instruction for instruction (`identity:
   ... exact`), so every cycle has an owner: fetch (refill / cache-off), flag stall, KRAM-latch stall, other KING-bus
   waits, loads behind I/O writes, DRAM page changes, DRAM write queue.
2. **How many cycles are wasted between KING writes?** For each KRAM data write it reports the CPU's stall at the write,
   the cycles since the previous write, the latch's hold, and the time the latch sat idle before the write. *stall* is
   the useful number: independent work up to that many cycles can be moved in front of the write for nothing.
3. **What if?** It reruns the window with one thing changed and everything else as recorded:
   - `--latch N`, `--latch-idle N`, `--latch-add N`: the KRAM latch (pcfxemu: 12 clk idle; console probe 11.4 clk idle;
     the "16 clk a write" folklore).
   - `--uncached LO-HI`: code fetched with the cache off, as if CHCW's ICE were cleared around it.
   - `--no-flag LO-HI|all`: no flag-use stalls (an upper bound for the compiler's flag-stall pass).
   - `--no-kwait`: no KING-bus waits (an upper bound for overlapping work with KING output).

```sh
tools/v810sim/ktrace.sh game.cue build/game.kt 3000 4 --pad SELECT     # fields 3000..3003, ~2.7 MB a field
python3 -I tools/v810sim/v810sim.py build/game.kt --elf build/game.elf \
    --annotate king_kram_write_n --try-uncached 4 -- --latch 16
```

Two more reports cover the other usual targets:
- `--pages N` (DRAM pages): the N largest page conflicts. Each row is who changed the open 2 KB page (code fetch, load or
  store, the function, the data symbol or function in the page) and who had opened it before. That names the two arrays,
  or the code and data, that ping-pong.
- `ld-solo` column (load pairing): loads not right behind another load or a `mul`/`div`. Each pays 1 issue clk more than
  a paired one, so the column is what clustering loads could save (in compiled C, a scheduler change; in assembly, by hand).

`v810sim.py` builds `v810sim.c` on first use (`~/.cache/v810sim`) and needs llvm-nm and llvm-objdump (`V810_LLVM`). It
prints the replay summary, functions by cycles with their stall columns (and the what-if column), the KING-writing
functions with each write instruction, `--annotate`d disassembly with per-instruction cycles and stalls, and
`--try-uncached N`: one replay per KING-writing function with that function cache-off. `v810sim.c` alone gives the
summary, the gap and stall histograms, and `--csv` (one row per instruction address).

## What the replay keeps and what it recomputes

It recomputes instruction fetch (hit / refill with the DRAM page change, cache-off word costs by the previous bus cycle,
taken-branch refetch, the 4n+2 target clock), the open DRAM page for every RAM access, and the KING bus: each write's
queue wait, the bus cycle's start behind the busy bus and the KRAM latch, the latch's hold, reads behind queued writes,
and RAM loads behind an I/O write. It keeps as recorded:
- base instruction costs and load/store pairing (they do not depend on state);
- each write's bus-cycle length, its per-line I/O hold, and the latch's hold unless `--latch*` replaces it. The latch hold
  depends on the raster position (BG fetch windows), so a what-if that moves writes by many cycles is approximate;
- DRAM write-queue waits and turnaround (posted RAM writes), interrupt entry costs, KRAM read waits, DMA.

Checked exact (replay = trace, every instruction) on the Xenosaga port's roam, kos, battle, xb demo (150 fields across
program loads with cache clears) and game menu, and on the BIOS from power-on (cache-off code). A HALT's cycles (waiting
for an interrupt) are counted as idle. A loop that polls for the raster or a flag soaks up any cycles a what-if saves
before it: read the per-function columns, not just the total. A replay of pcfxemu, not a measurement of retail hardware.

## Findings so far (pcfx_xeno, 2026-12-11)

- roam, 60 fields from 3000 (about one picture, 21.5 M cycles): DRAM page changes 11.1% of all cycles (the rasterizer:
  `pfxr_fill_body` 0.70 M, `pfxr_fetch_v810` 0.26 M), fetch 2.9%, KRAM-write stalls 2.1%, flag stalls 1.5%, DRAM write
  queue 0.6%.
- The picture upload is a burst: libgamefx's `king_kram_write_n` (4 loads, 4 back-to-back `out.h`) writes 66 K words from
  the field interrupt at 12.5 clk a word and waits ~6.9 clk at each. A 4-field window that catches it shows 32% of its
  cycles stalled there: pick the window to match the question (`make kwait` over a whole picture for the budget).
- A loop of KING writes does not gain from running cache-off: pcfxemu's console fit charges 6 clk for a code word
  fetched right after an I/O access, and 1 after a RAM access. `king_kram_write_n` cache-off: +447 K cycles a picture (+2.1%; +190 K with a 16-clk latch, which hides more of it).
- All flag stalls removed: -1.5% (the compiler's pass already hides most; what is left in compiled C is mostly `cmp`/`add`
  right before a branch with only flag-writing ALU work above it, e.g. pfxr.c's rows_fill / rows_flat / rows_solid 125 K).
- DRAM page conflicts (`--pages`): the rasterizer's frame stores (`g_fb`) against the `g_wytab` loads (pfxr_flat_body
  85 K CPU cycles, plus the stores' own changes on the write queue), `g_s` against itself (a struct over several pages:
  pfxr_fetch_v810, roam_cull_v810, pfxr_cull_*), the stack page against `g_went` / `g_s` in pfxr_draw_v810.
- Unpaired loads: 877 K a picture (4.1%) at most, mostly in hand assembly.
- KRAM latch 16 clk instead of the recorded ~12: +260 K cycles a picture (+1.2%); 11 clk: -67 K.
