# Cycle-trace replay (`v810sim`): KING write stalls, load-address waits, fetch, flag stalls, DRAM pages

`ktrace.sh` records every instruction a PC-FX program runs over a few fields with the cycles pcfxemu charged it. It uses a
profiler build of pcfxemu with `V810_KTRACE_OUT`, trace format **v2** (pcfxemu `docs/v810-ktrace.md`; the v2 fields are in
`mednafen/hw_cpu/v810/v810_ktrace.[ch]`, the load-address wait in `v810_oploop.inc`). `v810sim.c` replays the trace offline:
the 1 KB icache's tags and the one open 2 KB DRAM page, KING's two-deep I/O write queue with the KRAM write latch, and the
load-address (AGEN) wait from the register writers. It answers three questions:

1. **Where do the cycles go?** Each instruction's clock is split into fetch, flag stall, load-address wait, KRAM-latch stall,
   other KING-bus waits, loads behind I/O writes, DRAM page changes of loads, DRAM write queue. The replay first reproduces the
   emulator's clock (`identity: ...`), so the split has an owner for every cycle.
2. **How many cycles are wasted between KING writes?** For each KRAM data write it reports the CPU's stall at the write, the
   cycles since the previous write, the latch's hold, and the time the latch sat idle before the write. *stall* is the useful
   number: independent work up to that many cycles can be moved in front of the write for nothing.
3. **What if?** It reruns the window with one thing changed and everything else as recorded (see below).

```sh
tools/v810sim/ktrace.sh game.cue build/game.kt 3000 4 --pad SELECT     # fields 3000..3003, ~5 MB a field
python3 -I tools/v810sim/v810sim.py build/game.kt --elf build/game.elf --annotate king_kram_write_n -- --no-agen all
```

## What the trace has, and what the replay recomputes

| Component | Source | Notes |
|---|---|---|
| base instruction costs, load/store pairing | trace | state-free |
| instruction fetch (cache miss burst, hit waits, cache-off words, 4n+2 target) | **trace** (`ic`, `unc`, `bt2`) | the replay follows the cache tags and the open page through the bursts; its own fetch clk (the cache-off prefetch queue) are used only inside `--uncached` ranges, and checked against the trace where the emulator ran cache-off |
| **load-address wait** (AGEN) | **recomputed** from the writer timeline (`areg`, `wreg` per instruction) | a load/store whose base register was written by one of the last two instructions waits until that value is ready: 3 clk after an ALU writer ends, 4 after a load |
| flag-use stall | trace | the emulator's `flags_ready` is not replayed; `--no-flag` removes it |
| KING-bus waits (posted-write queue, KRAM latch, reads behind writes) | recomputed (a write's bus hold before KING sees it: trace) | `--latch`, `--latch-idle`, `--latch-add`, `--no-kwait` |
| DRAM page change of a load | trace (with `--uncached`: recomputed) | the model follows the display-line bus hold (`RAMHOLD`), which closes the page; where it differs from the trace is counted (`DRAM page model: ... differ`) |
| DRAM write queue / turnaround | trace (with `--uncached`: recomputed) | two-deep posted store queue (core.c `RAM_Store`); differences are counted on the same line |
| taken branch after a load, store, port access or MUL (`br-busy`) | recomputed | pcfxemu 3144214, console 2026-12-27: 1 clk more, cache on only; in the base cost, shown as its own column |

The replay's open-page model feeds `--pages` (conflict attribution), where it is a diagnostic: its page-change count is not the
trace's.

## Reports

- The header line `identity:` says whether the replay reproduces the trace clock (`exact` or `DIFFERENT`, with the instructions
  that differ, by kind). `load-address wait model:` counts loads and stores whose recomputed wait differs from the emulator's.
- The function table: cycles, and per function the fetch, flag, **ld-addr** (load-address wait), DRAM page, KRAM / KING waits,
  load waits and DRAM queue; `ld-solo` (loads not right after a load or mul/div, 1 clk each that clustering could save).
- `--annotate F`: per instruction, the same columns.
- `--csv FILE`: one row per instruction address; the `agen` column is the load-address wait.
- `--pages N`: the N largest DRAM page conflicts (who changed the open page, who had opened it before).
- `--try-uncached N`: one replay per KING-writing function with that function fetched cache-off (see `--uncached` below).

## What-ifs

- `--latch N`, `--latch-idle N`, `--latch-add N`: the KRAM latch (pcfxemu: 12 clk idle; console probe 11.4 clk idle; the
  "16 clk a write" folklore). A window with sparse KRAM writes (gaps of 40 clk or more) does not move until the latch is
  about 30 clk.
- `--no-agen LO-HI|all`: no load-address waits: the upper bound for scheduling the base register's writer earlier.
- `--no-flag LO-HI|all`: no flag-use stalls (an upper bound for the compiler's flag-stall pass).
- `--no-kwait`: no KING-bus waits (an upper bound for overlapping work with KING output).
- `--uncached LO-HI`: code fetched cache-off, as if CHCW's ICE were cleared around it. The fetch follows pcfxemu's
  4-word cache-off prefetch queue (v810_cpu.c `V810_RDOP`, FE_game hwtest6 page 4): the queue fills one word per
  FILLWORD + 2 clk while the last bus cycle was a fetch, a data access stops it, a word outside it starts a new queue
  (+ UNC_WORD after a data access), a taken branch empties it. Each RAM fetch word first pays the once-a-line bus hold
  (core.c `RAMHOLD`: 22 clk of every 1,365, mask 0x14C holds fetches, and a hold since the last DRAM cycle closes the open
  page); the trace header carries the hold's phase and parameters and the queue's state at the first instruction (pcfxemu
  2026-12-13; older traces: no hold, empty queue). Entering and leaving the range costs `--unc-toggle` clk each way
  (default 17: pcfxemu charges 17 for an `ldsr` to CHCW, console hwtest4 page 2). Checked against the emulator's own
  cache-off code: power-on fields 0..1 of the roam disc, 0 of 90,199 differ (BIOS ROM); a hello-based test disc that
  clears CHCW's ICE in its main loop, fields 1200..1203, 0 of 309,993 differ (all from RAM; 1,161 without the hold, 3 with
  an empty starting queue). Only the range itself runs cache-off; its callees stay cached. Not modelled: other code
  the CHCW write would need around it (stsr / or / and).

## Status against pcfxemu 65ac648 (2026-12-29)

pcfxemu's cache-off fetch, cache clears and branch clock changed after 2026-12-13 (d94f795, 47c1653, 1d5c9d1, aff5894, 3369b99, 3144214), and the
cache-off model here no longer matched: 91,044 of 196,467 instructions of a RAM test differed. It now follows them: a sequential miss requests
the next two words at once, a hit frees the bus, a fetch waits for the posted stores and a prefetch is dropped behind them, a load's or port read's second half does
not prefetch, and the queue starts empty when the cache goes off. The header carries the state this needs (posted store, last DRAM cycle, branch
clock: 1,344 bytes; older traces still load, with a few differences at their start).

`tools/v810sim/test.sh` runs the checks (they need a BIOS):
- identity exact, cache-off model 0 of 196,467 different; power-on fields 0..1 (BIOS ROM): 1 of 90,203;
- 40 fields of a game, twice (5.7 M and 3.9 M instructions): exact, and the DRAM page and store queue models 0 different (3,102 and 1,335 loads before);
- `--uncached` as a prediction: the test program recorded with the cache on, replayed cache-off, 5.50 clk an instruction; really cache-off 5.48.
  Before 5.66, from a model that charged recorded waits which cache-off fetches change. Earlier `--try-uncached` figures below are from older models.

## Identity status (2026-12-13)

The roam window (fields 3000..3007, `make ktrace-roam KTRACE_FIELDS=8`, 1,454,124 instructions, 2,866,482 cycles):

- replay 2,866,482 cycles: **exact** (0 instructions differ). Until 2026-12-13 the replay was 20 clk short at 4 KING writes:
  the CPU's bus hold before an I/O write (pcfxemu core.c `BUSHOLD_W`: the display-line bus hold and the posted-DRAM-write
  wait) delays the write's slot on the KING bus, which the replay did not apply. It now takes that hold from the record
  (the access's clk less KING's `wait + issue`) and starts the write after it.
- load-address wait model: 0 of 328,034 loads and stores differ.
- fetch: exact (taken from the trace).
- DRAM page model: 671 loads differ from the open-page model (bus holds close the page); the trace's values are used.

Earlier replays (2026-12-11, format v1) were not exact: the replay used a flat 6 clk refill, while pcfxemu's cached fetch is
a timed 4-word burst (`V810_IFill`, `v810_fit_fill_lat/word/ahead`); the load-address wait was not in the trace at all.

## Findings

2026-12-13, roam fields 3000..3007 (8 fields, the format-v2 trace above):

- Load-address waits: 39,128 clk, 1.37% of the window's cycles (328,034 loads and stores). The largest:
  `_pfxr_cull_sort` 13,128 (12% of the function's cycles), `_pfx3_verts_v810` 10,168 (1.3%), `_pfxr_draw_v810` 6,237 (4.7%),
  `_pfxr_grad_tiny` 6,204 (2.2%). `--no-agen all` takes 39,128 off the window (`-1.37%`), exactly the column's sum.
- Flag-use stalls: 60,346 (2.1%); `--no-flag all` takes them off.
- KRAM latch: no effect in this window below ~30 clk (sparse writes; 446 KRAM writes, 1,330 clk of CPU stall).

2026-12-11, roam 60 fields from 3000 (format v1, about one picture, 21.5 M cycles; the replay's fetch was approximate then):

- DRAM page changes 11.1% of all cycles (the rasterizer: `pfxr_fill_body` 0.70 M, `pfxr_fetch_v810` 0.26 M), fetch 2.9%,
  KRAM-write stalls 2.1%, flag stalls 1.5%, DRAM write queue 0.6%.
- The picture upload is a burst: libgamefx's `king_kram_write_n` (4 loads, 4 back-to-back `out.h`) writes 66 K words from the
  field interrupt at 12.5 clk a word and waits ~6.9 clk at each. A 4-field window that catches it shows 32% of its cycles stalled
  there: pick the window to match the question (`make kwait` over a whole picture for the budget).
- A loop of KING writes does not gain from running cache-off: pcfxemu's console fit charges 6 clk for a code word fetched right
  after an I/O access, and 1 after a RAM access. `king_kram_write_n` cache-off: +447 K cycles a picture (+2.1%; +190 K with a
  16-clk latch, which hides more of it). (That figure is from the old cache-off rule: re-measure in the emulator.)
- All flag stalls removed: -1.5%.
- DRAM page conflicts (`--pages`): the rasterizer's frame stores (`g_fb`) against the `g_wytab` loads, `g_s` against itself
  (a struct over several pages), the stack page against `g_went` / `g_s` in pfxr_draw_v810.
- Unpaired loads: 877 K a picture (4.1%) at most, mostly in hand assembly.
- KRAM latch 16 clk instead of the recorded ~12: +260 K cycles a picture (+1.2%); 11 clk: -67 K.

## Limits

- Emulator model only: a replay of pcfxemu, not a measurement of retail hardware. The emulator's timing is fitted to console
  tests (see the pcfxemu source comments for each constant).
- The trace belongs to the build that made it: keep the ELF with it (`--elf`).
- A HALT's cycles (waiting for an interrupt) are counted as idle.
