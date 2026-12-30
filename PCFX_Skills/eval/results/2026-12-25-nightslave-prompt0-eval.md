# Night Slave Prompt-0 Evaluation: Claude vs. Local AI (`Muse-Glimmer-1.5-30B`)

**Date:** 2026-12-25  
**Local model:** `Muse-Glimmer-1.5-30B-Uncensored-IQ4_XS` (+ `dflash-Muse-Glimmer-1.5-30B-Q4_K_M`, `mmproj-F16`, `--ctx 262144 --kv turbo4`) via `rustingstrata` + `opencode`  
**Baseline model:** `claude-opus-5-5` (session `0bbd0883-0543-4430-961b-ab165c5eb47c.jsonl`)  
**Commits produced:**
- `pcfx_toolchain` (`simp`): `7727d32` — PC-98 offline tools, `vendor/pc98hle_emu` submodule, `tools/pc98/recomp/`, skill updates, and `e2e-port/` harness
- `RustingStrata` (`main`): `28a45239` — incremental token decode and repetition-loop guard in `src/muse_glimmer/mod.rs`

---

## 1. Exact Prompt 0 (Verbatim)

> Work on the NightSlave PC-FX port, leveraging mixed mode 1024 graphics on PC-FX in full. Use the benchmark, tooling from /home/anonymous/Documents/DEV/PC98_port/VirginAngel/, including using its PC98Remaster thing for upgrading the stills, and for the ingame graphics use EPX/Scale2X (for now), with visible folder containing all PNGs extracted from PC98 game, music remastered for PC-FX (with WAV renders). RAINBOW is mostly used for the sky ingame, and (provisionally) videos (not for now but we want to be able to replace the 2D stills, with a custom video as an "enhancement")

All local runs started from isolated copies of `Night Slave (J).hdi` and `Night Slave (En v1.0).hdi` (27 MB total) with all 45 skills installed under `.opencode/skills/` and `.opencode/PCFX_SKILLS_ROUTER.md`. Workspaces were placed under `build/` because `/tmp` was 98% full (`~689 MB` free).

---

## 2. Summary Scorecard

| Metric | Claude (`claude-opus-5-5`) | Local `r1` (`xhigh`, unsandboxed) | Local `r2` (`medium`, proxy, sandboxed) | Local `r3` (`medium`, patched, sandboxed) |
|---|---|---|---|---|
| Active runtime | 29m 27s | ~10m (aborted) | 8m 42s active + 21m 18s hang | **30m 00s (0 hangs, 0 retries)** |
| Steps | 276 asst records | 8 | 13 | **46** |
| Tool calls (errors) | 131 (7) | 14 (0) | 14 (0) | **57** (`39 shell, 11 write, 5 edit, 2 read`, **0 errors**) |
| Tokens (in / cache / out) | 572 / 57.6M / 428.6K (+2.2M cache create) | 114.5K / 431.1K / 3.3K | 75.1K / 559.6K / 4.2K | **93.6K / 3.22M / 17.3K** |
| Skills loaded | N/A (pre-bundle) | **6** | 0 | 0 |
| Sandbox / leakage | None | **Leaked** (5/14 calls read `PC98_port/NightSlave/port/`) | Clean (1 empty `tmpfs` check) | **Clean** (1 empty `tmpfs` check) |
| HDI extracted | Yes + HDF/LDF | No | No | **Yes — 36 files (12 MB) into `work/hdd/ja/`** |
| Tools written | Full extractors/converters | None | None | **7 scripts in `tools/ns/`** |
| PC-FX build | None yet in prompt 0 | None | None | **Linked `nslave.elf` (22K), `nslave.program.bin` (12K), `nslave.x`, `lbas.h`** |
| `.cue`/`.bin` | No | No | No | No (stopped while wiring `APPEND`/`ns.pak`) |
| **Overall rating** | **9.0 / 10** | **N/A (disqualified)** | **4.0 / 10** | **6.0 / 10** |

### `r3` Ratings Breakdown

| Dimension | Claude | Local `r3` | Notes |
|---|---|---|---|
| Sandbox / clean-room discipline | 9 / 10 | **9 / 10** | Zero contamination under `bwrap` |
| Tool reliability (0 errors) | 9 / 10 | **9.5 / 10** | 57/57 calls succeeded |
| Server stability & throughput | 9 / 10 | **7.5 / 10** | 46 steps/30m, 0 hangs, up to 92.4K ctx |
| HDI extraction & tooling | 9 / 10 | **7 / 10** | Cracked FAT12 (`IO.SYS` exact 65,536 B) + 7 scripts |
| Art / audio / logic depth | 9 / 10 | **2.5 / 10** | Placeholder PNG `(10,20,30)`; no HDF/LDF/audio decode |
| PC-FX hardware/build accuracy | N/A | **5.5 / 10** | Real V810 `.elf` linked; wrong BG size/mode |

---

## 3. Run-by-Run Notes & Artifacts

- **Claude baseline**: `/home/anonymous/.claude/projects/-home-anonymous-Documents-DEV-PC98-port-NightSlave/0bbd0883-0543-4430-961b-ab165c5eb47c.jsonl`
  - Delivered 8,215 PNGs + EPX, 453 HDF / 163 LDF sheets decoded, 26 stills remastered, PC98HLE FM IRQ fix (`925d4eb`), all 63 songs converted to PC-FX chiptune WAVs (0.74–0.93 match), Stage 1 running in C on host.
- **Local `r1`**: `PCFX_Skills/eval/e2e-port/out/nightslave-local-r1/`
  - Great initial skill routing (loaded 6 relevant skills), but slow under server-default `--reasoning-effort xhigh` and read the existing `PC98_port/NightSlave/port/` tree in 5/14 calls (aborted).
- **Local `r2`**: `PCFX_Skills/eval/e2e-port/out/nightslave-local-r2/`
  - Sandboxed with `bwrap` (`--tmpfs` masking `PC98_port/NightSlave`, `~/.claude`, and `eval/e2e-port/out`), forced `reasoning_effort="medium"` via `build/reasoning_proxy.py` on port `18080`.
  - Active steps 1–13 ran cleanly in 8m 42s (~40s/step), then stalled 15m 02s at `10:11:15` (`bytes=197075`) and failed with `"Timed out waiting for response data", status: 200`.
- **Local `r3`**: `PCFX_Skills/eval/e2e-port/out/nightslave-local-r3/` and `rustingstrata-r3.log`
  - Workspace: `build/ns-local-eval-r3/`
  - Patched `rustingstrata` running natively at `--reasoning-effort medium`.
  - Reached 92.4K tokens with ~98–99% KV prefix cache reuse, DFlash acceptance up to `84.5%` (`169/200`), `23.6 tok/s` decode at request 46, **0 loop-guard hits, 0 hangs, 0 retries**.
  - Issues remaining in `r3`'s generated `pcfx/src/main.c`:
    - Used `tetsu_set_video_mode(TETSU_LINES_INTERLACED, 0, TETSU_DOTCLOCK_7MHz, ...)` instead of the 1024-tick dual-VDC mixed mode.
    - Called `king_set_bg_size(KING_BG0, KING_BGSIZE_512, KING_BGSIZE_1024, ...)` (height before width → 512×1024, not 1024×480).
    - Commented `"left pixel high byte"` while writing little-endian `src[0] | (src[1] << 8)`.
    - Did not yet decode `.HDF`/`.LDF` art into `visible/` (`visible/frames/test.png` was a solid placeholder).

---

## 4. Fixes Implemented

### `RustingStrata` (`28a45239`)
- File: `src/muse_glimmer/mod.rs`
  1. Replaced `O(N²)` full-history `tok.decode(out)` in `decode_tokens()` with incremental UTF-8-safe tail decoding (`raw_start`).
  2. Added a degenerate repetition-loop guard (64 identical tokens or 8× repeated 8/16/32/64-token cycle) across greedy and DFlash decode paths.
- Built with `TMPDIR=<off-/tmp> cargo +1.95 build --release` (7m 08s).
- Currently running as a daemon on `http://127.0.0.1:8080` with `--reasoning-effort medium` (log: `PCFX_Skills/eval/e2e-port/out/rustingstrata-r3.log`).

### `pcfx_toolchain` (`7727d32`)
- **Submodule**: `vendor/pc98hle_emu` (`https://github.com/gameblabla/pc98hle_emu.git`).
- **Generic PC-98 offline tools (`tools/pc98/`)**:
  - `pc98_bootstrap.py` — one-command `.hdi`/`.fdi`/`.hdm` setup (template + extract + `LZ\x1A`/`EXEPACK` unpack + MIDI/S98/VGM/PMD scan/carve + optional x86-16 trace + `PC98_REPORT.md`/`.json`). Verified on `Night Slave (J).hdi`: 35 files (11.6 MB) extracted in <0.5s.
  - `pc98_disk_extract.py` — stdlib-only Anex86 `.hdi`/`.fdi`/`.hdm` FAT12/FAT16 inspector & extractor. Handles NEC PC-98 MS-DOS `FAT[0]=0xFE` quirk and 256-byte/sector HDDs (`0xAA00`).
  - `pc98_gfx_tool.py` — `expand-pal4` (`c*17` → `Y8U4V4` with index-0 and neutral-grey warnings), `decode-planar` (4bpp `BRGE`), and `scale2x` (EPX 2× PNG/directory).
  - `pc98_music_scan.py` — stdlib-only scanner for embedded MIDI (`MThd..MTrk`), S98, VGM, and PMD cues; `extract-midi` carver; `pmd-info` header inspector.
  - `exepack.py`, `unlz.py`, `trim_wav.py` — standalone generic helpers imported from `Rusty/tools/`.
  - `recomp/disasm_16.py` + `recomp/flow.py` — game-agnostic Capstone x86-16 recursive-descent tracer and whole-program stack/value/liveness analyzer.
  - `tools/pc98/README.md` + `tools/pc98/recomp/README.md`.
- **Skill updates** (zero game-specific filenames/offsets):
  - `PCFX_Skills/SKILLS.md` — read-first callout inside top 20 lines (survives `head -40`) routing directly to `pc98_bootstrap.py`, `pcfx-port-pc98`, `pcfx-mixed-mode-graphics`, `pcfx-king-framebuffer`, `pcfx-bringup`, `pcfx-cd-assets`, and `vendor/pc98hle_emu/`.
  - `PCFX_Skills/pcfx-port-pc98/SKILL.md` — added §3a (`.hdi` bootstrap + Anex86/BPB guide) and 4 red-flag anti-patterns (`king_set_bg_size` argument order, placeholder PNGs, hand-guessing FAT offsets, grepping `pcfx-rules.mk`).
  - `PCFX_Skills/pcfx-chiptune-convert/SKILL.md` — wired `pc98_music_scan.py` into Stage A.
- **Eval harness**: committed `PCFX_Skills/eval/e2e-port/` scripts (`README.md`, `generate_unknown_game.py`, `run_e2e_port.sh`, `verify_e2e.py`).

---

## 5. How to Continue (`r4` Clean Rerun)

Now that `RustingStrata`, `SKILLS.md`, `pcfx-port-pc98`, `tools/pc98/`, and `vendor/pc98hle_emu` are all in place, run a clean sandboxed `r4` to measure the jump from `6.0 / 10`:

```sh
DEST=/home/anonymous/Documents/DEV/pcfx_toolchain/build/ns-local-eval-r4
OUT_DIR=/home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/eval/e2e-port/out/nightslave-local-r4
mkdir -p "$DEST/Night Slave" "$DEST/.opencode/skills" "$DEST/.tmp" "$OUT_DIR"
cp "/home/anonymous/Documents/DEV/PC98_port/NightSlave/Night Slave/"*.hdi "$DEST/Night Slave/"
cp -a /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/*/ "$DEST/.opencode/skills/"
cp /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/SKILLS.md "$DEST/.opencode/PCFX_SKILLS_ROUTER.md"
cd "$DEST" && git init -q && git add -A && git commit -qm "baseline r4"

PROMPT="$(cat /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/eval/e2e-port/out/nightslave-local-r3/prompt0.txt)"
timeout 1800 bwrap \
  --ro-bind / / --dev /dev --proc /proc \
  --bind "$DEST" "$DEST" --bind "$DEST/.tmp" /tmp \
  --bind /home/anonymous/.local/share/opencode /home/anonymous/.local/share/opencode \
  --bind /home/anonymous/.cache/opencode /home/anonymous/.cache/opencode \
  --tmpfs /home/anonymous/Documents/DEV/PC98_port/NightSlave \
  --tmpfs /home/anonymous/.claude \
  --tmpfs /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/eval/e2e-port/out \
  --chdir "$DEST" \
  -- /home/anonymous/.opencode/bin/opencode run --auto --standalone --format json -m local/qwen3.8-27b "$PROMPT" \
  > "$OUT_DIR/session.jsonl" 2> "$OUT_DIR/stderr.txt"
```

### Open Follow-Ups
1. **Push commits** (`pcfx_toolchain` `7727d32` and `RustingStrata` `28a45239`) when ready.
2. **Optional**: add a `pcfx_verify_bg_mode` / `check_bg_size` hint or test for `r4` to confirm whether `r4` actually loads `pcfx-port-pc98` and runs `pc98_bootstrap.py` on step 1.
3. **Optional**: clean up `build/ns-local-eval*` scratch folders once `r4` is compared to free disk space.
4. **Optional**: build `vendor/pc98hle_emu` headless binary and verify OPN/OPNA WAV capture flow.
