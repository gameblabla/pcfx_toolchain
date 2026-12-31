# PC-FX skill bundle — index and router

Forty-eight knowledge modules (42 PC-FX modules + 6 general graphics/restoration modules under "Other"). Each is a directory with a
`SKILL.md`; some ship runnable tools next to it.

> **Read the router first (do not truncate with `head -40`).** Open **only** the
> skills named for your task **before** writing C code, build files, or disk
> extractors:
> - **PC-9801 / `.hdi` / `.fdi` port**: read `pcfx-port-pc98` first and run
>   `python3 tools/pc98/pc98_bootstrap.py <game.hdi> <dest> --trace-x86` (auto-extracts
>   `.hdi`/`.fdi`/`.hdm`, unpacks `LZ\x1A`/EXEPACK, scans/carves MIDI/PMD/S98/VGM, and
>   writes `PC98_REPORT.md`). Also ships `tools/pc98/pc98_gfx_tool.py`,
>   `tools/pc98/recomp/`, and `vendor/pc98hle_emu/`.
> - **Multi-engine / 1024-tick / 480i / mixed mode**: read `pcfx-mixed-mode-graphics`
>   (and `pcfx-mixed-mode-scrolling` if it moves) and `pcfx-king-framebuffer` (note `king_set_bg_size(bg, h, w, subh, subw)` puts
>   height **before** width, and KING/RAINBOW stay `256` wide while 7 MHz VDC is `341`
>   wide).
> - **Build / `APPEND` / `lbas.h` / CD image**: read `pcfx-bringup` and `pcfx-cd-assets`.

**How to use this file: find your symptom or task in §1, open only the modules it
names, and follow them literally.** They record what was measured on real hardware and
override general intuition about the machine. Do not load all of them at once unless
you have the context budget — §2 lists what each one is for.

---

## 0. Evidence priority for every task

When a hardware-facing fact is unclear or sources disagree, use this order — including
for a new bring-up, bringing up an existing project, debugging, refactoring, or
optimization:

1. Original Japanese Hudson Soft manuals in `DOCUMENTATION/ORIGINAL_JPN/`.
2. Confirmed real-hardware tests documented in the relevant skill.
3. `vendor/pcfxemu/` source, for emulator implementation behavior.
4. SDK/examples, local project evidence, emulator captures, and then general knowledge.

The original manuals are the ultimate hardware reference; the English translation is
incomplete and is only a convenience. `pcfxemu` can establish what the emulator does,
but cannot overrule the manuals or prove retail-hardware behavior. State conflicts and
unverified inferences explicitly instead of silently choosing a lower-priority source.

---

## 1. Router — go from symptom to module

### Starting or building

| Situation | Read |
|---|---|
| New project from zero | **pcfx-bringup** |
| **Plan a complete multi-module game or port from scratch** (budgets, layers, seams, milestones) | **pcfx-project-planning**, then **pcfx-bringup** |
| **Port a PC-9801 game** (640×400, 4bpp planar, text VRAM, OPN/OPNA, HDI/FDI) | **pcfx-port-pc98**, then **pcfx-project-planning** |
| New **3D** project from zero, or an asset and no code | **pcfx-3d-from-scratch**, then pcfx-bringup |
| Not sure what to do next / stuck / about to report a result | **pcfx-self-improve** |
| Won't boot / BIOS logo only / black screen / hang | **pcfx-bringup**, then pcfx-frame-timing §2 |
| **Worked before, broken after a change** (port, refactor, re-encode, toolchain/emulator update) | **pcfx-regression-triage** — before touching code |
| Code uses `eris_*` / `<eris/...>` / `-leris`, or was just moved to libpcfx | **pcfx-liberis-port** |
| Link errors, bad CD image | **pcfx-bringup** |
| Adding assets, loading at runtime, out of RAM | **pcfx-cd-assets**, then **pcfx-low-ram** (31 KB below the program) |
| **Burned CD-R not recognised by the console**, though its files verify | **pcfx-cd-assets §9** (the pre-gap; run the disc itself with `cdrom:/dev/sr0`) |
| **Loads for ever, drive light on**; a drive that stops answering | **pcfx-cd-assets §10**, then **pcfx-emulator-testing §10** (inject the fault) |
| Which RAM below 0x8000 is safe; hang before `main` after adding `.zbss` | **pcfx-low-ram** |
| **Area transitions pause 1–2s on 2× CD, or disc read cuts/rewinds CD-DA** | **pcfx-cd-assets §3** (pack end-to-end, co-locate transition art, read-ahead, end fades early, audit mid-song reads) |
| **Put a video (mp4/mkv) on a disc**, FMV intro/cutscene with sound, `Rainbow_Play` | **pcfx-rainbow §8** (`examples/rainbow-movie`: drop it in `input/`, `make`), then pcfx-audio §1b |
| Mixed-mode discs, MODE1/2352 or MODE1/2048, disc going to a **pressing plant**, DDP, audio track 1, gaps; data found on a CD-R but not on a pressed disc | **pcfx-cd-assets §7–§8** (TOC-first lookup; `make master` / `make ddp`; `tools/disc/README.md`) |
| Strict renderer: no newlib/libc, float, int64, software helpers, timer or IRQ handler | **pcfx-freestanding-runtime** |

### It draws the wrong thing

| Situation | Read |
|---|---|
| Bitmap / software-rendered output | **pcfx-king-framebuffer** |
| **Put a PNG/still picture onscreen**, or choose among 8bpp, 16-color, 64K/high-color, and 16M modes | **pcfx-2d-picture** first; it routes to KING BG0, VDC, RAINBOW, or the direct-YUV path and explains palette/index handling. |
| **Combine multiple video engines** (KING + dual VDC + RAINBOW + Tetsu priorities/palette/blanking) | **pcfx-mixed-mode-graphics** |
| **Mixed KING + VDC scenery that scrolls**; edges change width, dots blink or sprites slide while the view moves | **pcfx-mixed-mode-scrolling** (the `1024x480_example` is for stills) |
| Software-3D renderer black/blank; transform or page-flip bugs | **pcfx-3d-pipeline §1 first** — it names both causes — then pcfx-king-framebuffer, pcfx-emulator-testing |
| "Every piece works in isolation but the renderer draws nothing" | **pcfx-3d-pipeline §1b** (the MUL high word), then §1a (the CG-base units) |
| 480i / interlaced 3D: edges comb or every line pair looks swapped; a field shows a half-old picture | **pcfx-3d-pipeline §3** (matched pairs, field order, screenshot at even frame counts), then **pcfx-3d-rasterizer §8.1–§8.3** |
| **480i sky/background flicker or HUD text shimmer** | **pcfx-frame-timing §8** (matched field brightness, 2-line-high strokes, build-time text-box fit check) |
| **Drops frames despite 200+ idle scanlines per frame** | **pcfx-frame-timing §7** (idle-time pipelining + dirty-only updates) |
| Thin lines or a black top row on 3D pictures on a console only, clean in the emulator | **pcfx-3d-rasterizer §8.6** (KRAM address set while the beam reads the bank; writes on lines 20–21) |
| Horizontal pixel pairs swapped or single-pixel span edges wrong | **pcfx-king-framebuffer §2** for the byte-lane contract, then **pcfx-3d-rasterizer §1** for the span writer |
| Tiles, sprites, scrolling, sprite order | **pcfx-vdc-tiles-sprites** |
| RAINBOW background/sky/FMV, scrolling RAINBOW layer, RAINBOW stream looks wrong (right-side glitch, washed out, too large), black RAINBOW player, a movie that holds pictures or stutters | **pcfx-rainbow** (start from its §0 templates; movies §8) |
| Colours wrong, muddy, grey; matching a PC version's palette or baking art | **pcfx-yuv-palette** plus **pcfx-2d-picture** for indexed-image mapping; use **pcfx-color-verification** to check the output numerically. |
| Colours **smear or bleed to the right on a CRT** but look right on an LCD and in the emulator; the emulator warns of ILLEGAL COLORS | **pcfx-yuv-palette** ("Legal colours"), then **pcfx-emulator-testing** |
| **Index 0 dark smoke/background transparent, or metallic greys tint olive/green** | **pcfx-yuv-palette** (remap index 0; snap neutral greys to `U4=V4=8`), then **pcfx-color-verification** |
| **Foreground clouds/FX cut off gun barrel or wide ship/caption line** | **pcfx-vdc-tiles-sprites §7** (64/chip, 128 total, per-scanline limits; prioritize actors over decorative FX) |
| Full-screen fade or title transition is slow, or startup shows garbage | **pcfx-palette-transitions** plus **pcfx-frame-timing** and **pcfx-king-framebuffer**; check display initialization and KRAM address units. |
| Need to *prove* a colour is right, not just eyeball it; suspect a wrong colour-format assumption (RGB332/RGB555 instead of YUV) | **pcfx-color-verification** |
| Two subsystems corrupting each other's memory | **pcfx-kram-layout** |
| Tearing, flicker, one-field glitches | **pcfx-frame-timing** |
| A vblank wait that never returns; code polls `0x80000400`/VDC status | **pcfx-frame-timing** (VD-bit anti-pattern) |
| Colour-noise bands, especially on real hardware only | **pcfx-frame-timing** §3 |
| Looks right in emulator, wrong on hardware | **pcfx-emulator-testing** §7 |

### It's too slow

| Situation | Read (in this order) |
|---|---|
| Any performance work at all | **pcfx-v810-profiling** first — always; then the hunt list in **pcfx-fast-pixels §0** |
| Fast in emulator, slow on hardware; the renderer streams pixels to KING KRAM | **pcfx-king-framebuffer §5**, **pcfx-v810-performance §2.1**, then **pcfx-v810-cpu-model §9** for the unresolved model gap |
| Understanding the cost model | **pcfx-v810-performance**, **pcfx-v810-cpu-model** |
| Tuning placement / unroll / thresholds | **pcfx-optimize-loop** |
| A 3D renderer's design and budget | **pcfx-software-3d** |
| One large textured mesh must stay intact; 8bpp, outlines, target FPS | **pcfx-character-8bpp**, after profiling/performance |
| The answer is not derivable — placement, unroll, thresholds | **pcfx-self-improve** §4, **pcfx-optimize-loop** |
| Shared skeleton, compatible COLLADA clips, runtime animation/movement, compressed clip archive | **pcfx-character-animation**, plus pcfx-character-8bpp and pcfx-cd-assets |
| A per-pixel inner loop, span/column drawer, texture mapper | **pcfx-3d-rasterizer**, with **pcfx-v810-performance** |
| A mesh renderer (character, models): overdraw, triangle setup, 16bpp, 480i, upload cost | **pcfx-3d-rasterizer §0 and §8** (FE_game, the gold standard), then **pcfx-3d-pipeline** for the verified small version |
| Uploading a RAM frame to KRAM is slow; writes wait while the display fetches | **pcfx-3d-rasterizer §0, §8.6**, **pcfx-v810-performance §2.1** (console costs by fetch-slot load; spacing KING microprogram free slots apart) |
| Writing both VDCs (dual-VDC tiles/animation) is slow or stalls on each chip in turn | **pcfx-vdc-tiles-sprites §2** (`both_write`: alternate `0x404`/`0x504` `out.h` with 32-bit `ld.w`, and free-VRAM ring staging) |
| A clear or copy loop is hot, or a profile shows `memset`/`memcpy` | **pcfx-v810-performance §5** (clang loop-idiom calls; libgamefx `memset` is bytewise) |
| Hot code is spread over many functions; icache misses after every change | **pcfx-optimize-loop §5b** (a layout trained on fetch traces) |
| **Retrained `icache.ld` fewer simulated misses, or `-Os` on hot game logic** | **pcfx-optimize-loop §5b** (never trust simulated misses alone; sum matching steps; `-Os` can be ~8% slower on hot logic) |
| Writing or optimizing ordinary C for the V810 (LLVM clang); signedness, integer promotions, and generated code | **pcfx-v810-c**, then **pcfx-v810-profiling** and **pcfx-v810-performance** for measured performance work |
| A `float` appears anywhere | **pcfx-fixed-point** |
| Drawing pixels/spans at 8bpp or 16bpp is slow; choosing 8bpp vs 16bpp; uploading a RAM frame | **pcfx-fast-pixels**, then pcfx-3d-rasterizer |
| KING BG0 black beyond map edges, endless mode, BG0SUB size or BAT/CG placement | **pcfx-affine-floor §1**, **pcfx-king-framebuffer** |
| A ground / floor / road / sea plane under 3D (mode-7 style), or a software floor is too slow | **pcfx-affine-floor** |
| A model from another game or a DCC export (rip, COLLADA, glTF) must run on PC-FX; bones vs vertex animation; animation RAM too big | **pcfx-model-conversion**, then pcfx-character-animation |
| Hidden libc/libgcc calls, software divide helpers, timer/IRQ overhead | **pcfx-freestanding-runtime** |

### Other

| Situation | Read |
|---|---|
| Buttons, pad, mouse, scripted input | **pcfx-input** |
| **Save games / BackupRAM (`/SRAM`) / FX-BMP (`/CARD`)** | **pcfx-backup-saves** (always create a game directory in root, never write files into root) |
| PSG channel 2 clicks or stays silent after reset, LFO ports | **pcfx-audio §0**, `examples/psg-game/` |
| Sound effects, music, wrong pitch, garbage audio, streaming stereo ADPCM | **pcfx-audio** (§1b for rings/streams) |
| **Convert chiptune / FM / PSG music** (PC-98 OPN/OPNA, VGM, MOD, WAV) to CD-DA / ADPCM / SFX bank | **pcfx-chiptune-convert**, then **pcfx-audio** |
| **CD-DA music**: play a track, or it is silent, late, the wrong track, dies after a load, a frame drops now and then, or the game freezes at a track change | **pcfx-audio §2**, `examples/cdda-libgamefx/`, `examples/cdda-lowlevel/` |
| Need real working CD-DA/ADPCM/VDC/KING/microcode code, not only concepts | **pcfx-2d-code-examples** |
| Running/screenshotting/measuring the program | **pcfx-emulator-testing** |
| Need to see a screenshot, or need art from the user | **pcfx-vision-assets** |
| **Restore/inpaint/touch up artwork or cut out sprites/banners** (general offline graphics) | **codex-drawing-playbook**, then **svg-patch-inpaint** / **procedural-atmosphere** / **pixel-warp-blend** / **sprite-cutout-compose** / **video-optical-restore** |

### Cross-cutting rules that catch most bugs

1. **Profile before optimizing.** Every unprofiled guess made here was wrong.
   Multiplies are rarely the problem (13 clocks; a fully optimised renderer still spends
   ~13% of its cycles in `mul`, as a floor); *compares*, taken branches, *port reads* and
   KRAM writes into a fetched bank are expensive.
   Dense KING KRAM data writes can add hardware backpressure beyond the emulator's OUT
   opcode cost.
2. **A clean emulator run does not prove hardware correctness** — and for timing bugs
   it proves nothing at all. See pcfx-emulator-testing §7.
3. **No floats in a performance-critical renderer.** The V810's FPU exists but is slow
   (`mulf.s` 8–30 clk); `double` is soft-float and can evict the hot loop from the 1 KB
   cache. Float only in cold code or unusual ports ([pcfx-fixed-point] §1). For a strict no-runtime
   target, also audit the final map/ELF with **pcfx-freestanding-runtime**.
4. **Vertical blanking is raster 262 and 0..21**, not `>= 240`. Anything timing
   sensitive goes there and nowhere else.
5. **Define hardware constants once**, from the manual, and share them. Four private
   copies of a wrong predicate is a real bug that happened here.
6. **Report what you measured, including nothing.** "No measurable change" is a valid
   result; a 0.3% delta is not a speedup.
7. **Nothing on a disc is done until the disc ran** and a runtime check passed. And a
   check is only evidence after you have seen it **fail on a known-bad build**.
8. **Rebuild `pcfx-headless` after `vendor/pcfxemu` changes.** A stale binary hid a
   RAINBOW decoder fix from two agents (pcfx-emulator-testing §8).

---

## 2. The modules

| Module | Covers | Ships |
|---|---|---|
| `pcfx-bringup` | toolchain, linker script, crt0, disc build, working template | `template/` |
| `pcfx-project-planning` | planning a multi-module PC-FX game/port from scratch: output contract, budgets, layer/audio matrix, platform seams, vertical-slice milestones | |
| `pcfx-port-pc98` | porting PC-9801 games (640×400, 4bpp planar gfx, 4-bit palette expansion, text VRAM, 16-bit code separation, HDI/FDI extraction) | |
| `pcfx-mixed-mode-graphics` | combining KING + dual VDC + RAINBOW + HuC6261 Tetsu priorities, enable bits, chroma key, 512-entry palette map, KRAM/blanking rules | |
| `pcfx-mixed-mode-scrolling` | scrolling 480i KING + VDC scenery without shimmer: four phases, the art rule, fields, bands, KRAM map | `phase_mix.py` (solver and check) |
| `pcfx-low-ram` | RAM below 0x8000: tested-safe ranges, r0-relative state, crt0 and BIOS use, top of RAM | `lowtest.c` |
| `pcfx-chiptune-convert` | converting retro chiptune/FM/PSG audio to CD-DA, KING ADPCM rings, or packed SFX banks | `tools/audio/chiptune_convert.py` |
| `pcfx-3d-pipeline` | verified cube template in the FE_game shape (16bpp RAM frame, row-extent uploads, per-field KING IRQ; 240p 60 fps, 480i 30 matched pairs/s), the black-screen and `memset` traps, interlace, `make bench`, host oracle | `template/` |
| `pcfx-3d-rasterizer` | where pixels go (RAM frame vs straight into KRAM), FE_game's field-aware 16bpp renderer (near-to-far mask, 480-row pair raster, setup passes, uploads, measured history), span kernels in C and V810 asm, DRAM-page clustering, clipping | |
| `pcfx-3d-from-scratch` | output contract, renderer class, asset pipeline, frame chain, bring-up gates | |
| `pcfx-self-improve` | the agent loop: ground truth, profile routing, brute force, vision checks, honest reporting | |
| `pcfx-cd-assets` | LBA mechanism, CD→RAM/KRAM, DMA vs PIO, RAM budget, TOC-first data lookup, pressing layout and DDP (`make master` / `make ddp`), burned discs, drive hangs | |
| `pcfx-kram-layout` | KRAM pages, per-engine routing, coexistence, corruption | |
| `pcfx-king-framebuffer` | BG0 256-colour bitmap, KRAM layout, double buffering | |
| `pcfx-2d-picture` | Still-picture route selection, KING 2/4/8bpp and direct-YUV formats, 512-entry palette offsets, VDC 16-color groups | |
| `pcfx-vdc-tiles-sprites` | the two HuC6270s, BAT, SAT, scrolling, layering | |
| `pcfx-yuv-palette` | HuC6261 Y8U4V4, RGB conversion, legal colours (the default) and `ILLEGAL_COLORS`, palette layout | `rgb_to_yuv.py` |
| `pcfx-palette-transitions` | Static indexed-screen fades, blanking-safe palette updates, startup order, and a 60 Hz example | `examples/palette-fade` |
| `pcfx-color-verification` | numeric proof of on-screen colour vs. intended palette word; names wrong-colour-format bugs (RGB332/RGB555/RGB444 vs. real YUV) | `check_palette_reference.py` |
| `pcfx-frame-timing` | raster double-read bug, vblank window, 60/N, timer IRQ | |
| `pcfx-input` | FX-Pad and mouse, button masks, edge detection, scripting | |
| `pcfx-backup-saves` | BackupRAM (`/SRAM`) and FX-BMP (`/CARD`) saves via `<pcfx/filesys.h>`: mandatory per-game root directory, PC-FX FAT entry format, save/load template, `.srm` verification | |
| `pcfx-audio` | KING ADPCM, streaming stereo ADPCM rings, PSG, CD-DA, KRAM contention | `examples/cdda-libgamefx/`, `examples/cdda-lowlevel/`, `tools/rainbow/king_adpcm_beam.c`, `king_adpcm_enc.c` |
| `pcfx-2d-code-examples` | Copy-pasteable CD-DA/ADPCM, VDC 16-colour and 256-colour dual-VDC, KING scrolling, and microcode examples from working projects | |
| `pcfx-rainbow` | HuC6271 RAINBOW video: templates, stream format, still-image, PCFV and RMV2 movie authoring, the 256×448/480i Mode 2 Form 2 movie player (`Rainbow_Play`/`Rainbow_Service`), per-field re-arm, scrolling, layer mix, emulator gates | `tools/rainbow/`, `examples/rainbow-still/`, `examples/rainbow-movie/` |
| `pcfx-liberis-port` | liberis → libpcfx mapping, non-equivalent calls (VDC CR, KRAM pages, SCSI teardown), header collisions, baseline-first porting | |
| `pcfx-regression-triage` | worked-before/broken-now procedure: baseline, fresh emulator, hot-PC spin finding, map-based state, gated fix | |
| `pcfx-emulator-testing` | pcfx-headless, boot delay, input files, what it can't prove | |
| `pcfx-v810-performance` | instruction costs, icache, DRAM page, measured catalogue, retail KRAM write backpressure | |
| `pcfx-v810-c` | V810 clang C code generation, integer promotions and signedness, common code shapes, helpers, and a reproducible probe | `tests/` |
| `pcfx-v810-cpu-model` | emulator cycle-model implementation, stalls, hardware/profiler boundaries | |
| `pcfx-v810-profiling` | the profiler: CPI, icache, DRAM, flag stalls, hot PCs | |
| `pcfx-optimize-loop` | build knobs, automated search, noise floor, recording results | `search.py` |
| `pcfx-software-3d` | budgets, LOD, viewport, feasibility of a 3D design | |
| `pcfx-character-8bpp` | one large textured mesh kept intact, native 256x240 affine packing, UV/atlas fidelity, conditional finite-state output streams, compact scheduling, outlines | |
| `pcfx-character-animation` | any shared COLLADA base rig, influence-safe mesh, preserved root/body motion, manifest clips, PCA1 object-space animation, LZ4, CD DMA, viewer controls | |
| `pcfx-freestanding-runtime` | no newlib/libgcc/soft-float/int64/software-div/IRQ-handler runtime; source and ELF audits | |
| `pcfx-model-conversion` | rip/export → PC-FX pack: decimation, atlas, offline two-sided + depth bias, rigid-bone (matrix per bone) vs vertex-keyframe lerp animation, compression | |
| `pcfx-affine-floor` | perspective floor via KING BG0 rotation + per-line timer IRQ: table math, minimal handler, phasing | |
| `pcfx-fast-pixels` | 8bpp vs 16bpp by KRAM cost, byte order, span loop rules, magic division, memset trap, changed-row uploads | |
| `pcfx-fixed-point` | 16.16 / 8.8, mul/div idioms, tables, conversion procedure | |
| `pcfx-vision-assets` | looking at screenshots, asking the user for art | `describe_image.py` |

### Other (general graphics & restoration — not PC-FX-specific)

Reusable offline graphics, restoration, cutout, and video tools shipped under `tools/drawing/`:

| Module | Covers | Ships |
|---|---|---|
| `codex-drawing-playbook` | orchestrator for iterative offline graphics restoration, defect detection, tracing, masking, and diff verification | `tools/drawing/img_inspect.py`, `sample_palette.py` |
| `svg-patch-inpaint` | cel-shaded/anime region restoration via supersampled Inkscape SVG overlays and tight containment masks | `tools/drawing/svg_patch.py` |
| `procedural-atmosphere` | multi-octave mist/steam/fog, rain streaks, and Telea inpainting with ink/warm-tone protection | `tools/drawing/atmosphere_paint.cpp` |
| `pixel-warp-blend` | sub-pixel bilinear feature shifts, residual shifts, and ink-protected rectangular seam blending | `tools/drawing/region_shift.mjs`, `seam_blend.py` |
| `sprite-cutout-compose` | chroma-key/polygon cutout extraction, outer halo/glow, and layered banner composition | `tools/drawing/cutout_compose.py` |
| `video-optical-restore` | lossless `ffmpeg -c copy` trim, MD5/PCM verification, and BT.709 DIS optical-flow reference propagation | `tools/drawing/video_restore.py` |

`AGENTS.md` holds the project conventions and applies to all of them.

---

## 3. Using this bundle outside Claude Code

Nothing here depends on Claude. The modules are plain Markdown.

**With `pi`:**

```bash
# The wrapper points pi at the local server and, by default, ships only this
# router -- the agent then reads the one module it needs. On a local 27B that
# is the difference between a usable agent loop and a stalled one.
./PCFX_Skills/pi_pcfx.sh "your task"

# Preload every module instead (one-shot questions; ~60k tokens per turn):
PCFX_SKILL_MODE=full ./PCFX_Skills/pi_pcfx.sh "your task"
```

**With any OpenAI-compatible client:** concatenate what you need into the system
prompt. `eval/build_prompt.py` does this:

```bash
python3 PCFX_Skills/eval/build_prompt.py --mode all --out sys.md
python3 PCFX_Skills/eval/build_prompt.py --mode select \
        --skills pcfx-frame-timing,pcfx-emulator-testing --out sys.md
```

The full bundle is ~40k tokens — fine for a 128k-context model, but `--mode select`
via the router in §1 gives better answers, because the relevant module is not buried.

**Checking the bundle still teaches what it should:** `eval/` holds regression cases
built from real fixes in this workspace's git history, with a scorecard of how the
local model does with and without the bundle. See `eval/README.md`.
