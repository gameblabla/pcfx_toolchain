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

- roam (fields 3000..3003): 32% of all cycles (114 K a field) are CPU stalls at KRAM writes. libgamefx's
  `king_kram_write_n` (4 loads, 4 back-to-back `out.h`) uploads 16.6 K words a field from the field interrupt at 12.5 clk
  a word and waits ~6.9 clk at each.
- A loop of KING writes does not gain from running cache-off: pcfxemu's console fit charges 6 clk for a code word
  fetched right after an I/O access, and 1 after a RAM access. `king_kram_write_n` cache-off: +190 K cycles over 4 fields.
- All flag stalls removed: -1.3% in roam (the compiler's pass already hides most of them).
- KRAM latch 16 clk instead of the recorded ~12: roam +18%; 11 clk: -4.7%.
