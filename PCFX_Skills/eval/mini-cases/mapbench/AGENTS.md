# mapbench: a PC-FX (NEC V810) benchmark of a tactics map renderer

src/maprend.c draws the map (src/maprend8.c builds it again for 256-colour pixels: `#define MR8` + `#include "maprend.c"`),
src/mr_span8.S is the hot span in V810 assembly, src/main.c draws 48 pictures with a turning camera and times them.

    make cd          build the disc
    make fx-check    run it headless: one line, e.g. "mapbench 256x240 484 5.94 pic/s base 484 +0.0% ... check same"
                     484 = fields the 48 pictures took (lower is better); "check same" = every picture identical to the baseline
    make fx-bless    accept the current result as the new baseline (only after a kept change)

PC-FX skills: .opencode/PCFX_SKILLS_ROUTER.md routes to .opencode/skills/*/SKILL.md. Read the router first.
Profiling: `make prof` (per-function cycles, instructions, icache misses, stalls; see the pcfx-v810-profiling skill).
objdump: /home/anonymous/Documents/DEV/pcfx_toolchain/toolchain/v810-llvm/bin/llvm-objdump -d mapbench.elf
    icache.ld        the trained instruction-cache layout (make icache retrains it: ~2 min). Keep it while comparing source changes.
