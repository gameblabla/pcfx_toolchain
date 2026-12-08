# Instruction-cache layout (`make icache`)

The V810 instruction cache is 1 KB and direct mapped (128 lines of 8 bytes): two hot
functions whose addresses are equal modulo 1 KB evict each other on every call. These
tools place the hot functions of a program at offsets modulo 1 KB that minimise the
misses measured on real instruction-fetch traces, and fill the gaps with cold code so
the layout costs (almost) no memory. They come from the FE_game PC-FX port, which
took them from StarSoldier3D; there they cut simulated misses by 45-54% and gained
7-8% in fields per picture.

| File | Role |
|---|---|
| `layout.py` | parses the link map (ld.lld or GNU ld), simulates the cache exactly on the traces, drives the optimiser, writes the linker-script fragment |
| `layout_opt.c` | the optimiser (OpenMP); compiled on demand into `~/.cache/layout_opt` (needs `gcc`) |
| `mktrace.sh` | runs a disc in `pcfx-headless` up to a field, saves the state, then runs N fields in a copy of `vendor/pcfxemu` patched to log every cached fetch (`pcfxemu_trace.patch`, built once into `build/pcfxemu-trace`) |
| `train.sh` | traces a disc at several points in parallel and writes the fragment |

## Use

Every example links through `scripts/pcfx-rules.mk`, which by default:

- compiles with `-ffunction-sections`, so each function is a placeable unit;
- writes `build/NAME.x`, libgamefx's `v810.x` with `INCLUDE icache.ld` before the
  catch-all `*(.text)` when the project has an `icache.ld` (`ICACHE_LAYOUT`);
  without one the script is the stock `v810.x`.

```sh
make cd                                  # build the disc you want to train on
make icache ICACHE_AT="2000 2200 2400"   # trace 40 fields at each point, write icache.ld
make cd                                  # relink with the layout
make icache-eval                         # simulated misses; every unit landed at its offset?
```

`ICACHE=0` links without the layout and without `-ffunction-sections`. Trace points must
be inside the code you want fast and after the BIOS boot (~1700 fields): a trace of the
BIOS menu trains nothing. Use a scene that repeats (a benchmark mode) so two builds can
be compared; `MKTRACE_COMMANDS=FILE` feeds pad input to the warm-up run.

## Caveats

- Retrain after changing hot code. A stale fragment still links and still lands its
  units at their offsets; it only loses part of the gain.
- A retrained layout is not always faster than the one it replaces, and retrains from
  different starting layouts can differ by ~1%: measure before keeping it.
- A trace is from the emulator. The cache model (`layout.py --eval`) matches pcfxemu's
  miss count exactly; that is not proof of retail timing.
- Units larger than 1 KB conflict with themselves (`layout.py` reports them): split them.
