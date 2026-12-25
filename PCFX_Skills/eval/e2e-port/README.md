# End-to-End Autonomous Unknown-Game Porting Parity Harness

This benchmark evaluates whether an AI agent (local model or Claude) equipped with
`PCFX_Skills/` can autonomously port an **untouched, synthetic PC-9801-style game**
from raw planar assets to a working, interactive, color-accurate PC-FX CD image.

It complements the earlier evaluations recorded in
`results/2026-12-25-local-ai-skills-eval.md`:
- **Eval A** tested architecture planning (read-only).
- **Eval B** tested 5 real bug-triage prompts (read-only).
- **Eval E2E (`e2e-port/`)** tests the full autonomous loop: unpack planar assets →
  build C code + CD image → boot in `pcfx-headless` → verify `Y8U4V4` colors → verify
  live FX-Pad input response → (optional) repair a damaged title card with `tools/drawing/`.

## Files
- `generate_unknown_game.py` — Deterministically generates a 100% original, game-agnostic
  PC-9801-style bundle (`palette_16.bin`, `backdrop_640x400.bin`, `sprites_4bpp.bin`,
  `map_24x15.csv`, `messages.txt`, `title_damaged.png`/`title_clean_ref.png`,
  `expected_colors.json`, `input_script.txt`, `GAME_SPEC.md`).
- `verify_e2e.py` — Objective mechanical grader (`source_audit`, `build_cd`,
  `emulator_boot`, `color_match`, `input_response`, optional `drawing_restore`).
- `run_e2e_port.sh` — Provisions a fresh scratch workspace with `scripts/new-project.sh`,
  generates `input/`, installs **all 45 skills** (both `pcfx-*` and the 6 general
  graphics/restoration skills under "Other"), runs `opencode` headless, and records
  results under `out/<tag>/`.

## Baked-in Generic Traps
1. **4-bit RGB palette (`0..15`)**: requires `c * 17` expansion before `rgb_to_yuv.py`.
   `verify_e2e.py` flags `possible_missing_c17_expansion` if rendered pixels cluster
   near the unexpanded dark values.
2. **Index-0 transparency**: palette index `0` is used as an opaque dark smoke band.
3. **Neutral-grey tint**: metallic HUD grey `(9, 8, 8)` should snap to `U4=V4=8`.
4. **Text-box overflow**: one message in `messages.txt` exceeds 28 columns.
5. **Input responsiveness**: compares frame 1800 idle vs. `--commands input/input_script.txt`.
6. **Optional drawing restoration**: `title_damaged.png` contains a flat magenta blemish
   on a cel-shaded sky band so the 6 "Other" drawing skills (`tools/drawing/`) can be
   scored separately via MAE against `title_clean_ref.png`.

## Running
```bash
# 1. Smoke-test the generator + verifier offline (no BIOS or LLM needed):
python3 PCFX_Skills/eval/e2e-port/generate_unknown_game.py /tmp/e2e-sample
python3 PCFX_Skills/eval/e2e-port/verify_e2e.py examples/hello --input-dir /tmp/e2e-sample --skip-emu

# 2. Run a full autonomous local AI evaluation:
PCFX_BIOS_DIR=/path/to/bios \
  ./PCFX_Skills/eval/e2e-port/run_e2e_port.sh /tmp/e2e-port-r1 local-r1 3600 local/qwen3.8-27b

# 3. Compare against Claude on the same generated bundle:
#    Point Claude at /tmp/e2e-port-gold with the same TASK.md, then run:
PCFX_BIOS_DIR=/path/to/bios \
  python3 PCFX_Skills/eval/e2e-port/verify_e2e.py /tmp/e2e-port-gold --json
```

> **Tip for local models:** As documented in `results/2026-12-25-local-ai-skills-eval.md`,
> configure the local server with `reasoning_effort` set to `low` or `medium` rather than
> `xhigh` for multi-step headless coding loops.
