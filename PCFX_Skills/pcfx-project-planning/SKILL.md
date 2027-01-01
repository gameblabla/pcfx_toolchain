---
name: pcfx-project-planning
description: End-to-end planning and architecture blueprint for creating or porting a complete multi-module PC-FX game from scratch. Fixes local-model planning gaps by enforcing an output contract, KRAM/RAM/I-cache/CD budget worksheet, layer & audio ownership matrix, platform seams, vertical-slice bring-up order, and anti-pattern checks before writing code.
---

# PC-FX Project Planning & Architecture Blueprint

Use this skill **before writing game code** whenever starting a new PC-FX game or
porting an existing game (PC-98, DOS, arcade, 16-bit console, or decompilation) to
NEC PC-FX.

Small/local models routinely fail on multi-file projects not because they cannot write
a single C function, but because they skip upfront architecture, invent hardware limits,
or mix all subsystems together before booting a vertical slice. Follow the phases below
in order and output the **Planning Worksheet (§6)** before editing source files.

---

## Phase 1: Output Contract & Hardware Ceiling Audit

Fix the deliverable before choosing algorithms or writing code. Never let a later
"optimization" silently shrink the agreed resolution, asset count, or color depth.

| Constraint | Value to pin upfront | PC-FX limit / reference |
|---|---|---|
| Display mode | `256×240` (5 MHz) / `341×240` or `341×480i` VDC-only (7 MHz — **not** 320; center 320-wide games on VDC) / **2D-only** mixed-mode `427×480i`; **KING/RAINBOW are `256` wide only** | `pcfx-mixed-mode-graphics`, `pcfx-frame-timing`, `pcfx-2d-picture` |
| Active frame target | `60 fps` (1 field) / `30 fps` (2 fields) / `20 fps` | Vblank is raster `262` and `0..21` |
| Main RAM budget | `.text` + `.rodata` + `.data` + `.bss` + heap | **2 MB** total main RAM |
| KRAM budget | Page 0 words + Page 1 words | **1 MB** total: **2 pages × 262,144 16-bit words (`0x40000`)** in 4-Mbit mode (`REG.61 = 1`) |
| VDC VRAM | VDC0 + VDC1 | **128 KB** per HuC6270 (`0x8000` 16-bit words each) |
| Shared Palette | HuC6261 Y8U4V4 entries | **512** entries total (direct-YUV modes bypass it) |
| I-cache discipline | Hot loop footprint | **1 KB** direct-mapped V810 icache |
| Math discipline | Hot-path numeric format | Fixed-point (`Q8.8` / `Q16.16`); **no `float`/`double` in hot loops** |
| Disc layout | Boot program + `APPEND` assets + CD-DA tracks | Boot image small; large assets behind `append` in `cdlink.txt` |

**Roofline check first:** before promising 60 fps, estimate the theoretical floor for
your chosen pixel fill / tile upload / KRAM write volume. Remember every KRAM word is
**16 bits** (do **not** confuse bytes with words!):

| `256×240` KING plane | Bytes | **16-bit KRAM words** |
|---|---|---|
| 4bpp (16-color, 4 px/word) | 30,720 | **15,360** |
| 8bpp (256-color, 2 px/word) | 61,440 | **30,720** |
| 16bpp (64K YUV, 1 px/word) | 122,880 | **61,440** |

If pixel filling alone exceeds one 16.6 ms field (or 2× for 30 fps), adjust the display
architecture (e.g. move static layers to hardware planes, drop redundant full-screen
redraws) **in the plan**, not after coding.

---

## Phase 2: Layer & Audio Ownership Matrix

Never assign everything to one software framebuffer. Assign each element to the
cheapest hardware engine that can draw it cleanly:

| Scene element | Recommended owner | Details |
|---|---|---|
| Static/scrolling 2D backdrop, tilemap | **VDC0 BG** or **KING BG0..3** | Hardware scroll is free; all KING BGs must fit on **one** KRAM page |
| Foreground sprites, player, enemies, FX | **VDC0 SPR** / **VDC1 SPR** | Hardware sprites; keep SATB updates in vblank |
| Second parallax plane / 256-col art / portraits | **VDC1 BG** or **KING BG1** | See `pcfx-mixed-mode-graphics` |
| Crisp HUD, dialog box, text overlay | **VDC** tilemap layer | Keeps software buffer small and avoids redrawing text into KRAM |
| High-color still, sky, FMV cutscene | **HuC6271 RAINBOW** | Must be fed by KING SCSI/CD DMA; re-arm every field; decode before enabling |
| Software-rendered playfield / 3D viewport | **KING BG0** bitmap | 8bpp indexed or 16bpp Y8U4V4; row-extent upload from RAM work frame |
| Perspective ground / road / sea plane | **KING BG0** affine/rotation | See `pcfx-affine-floor` |
| Music (no runtime CD reads needed) | **CD-DA** (Redbook track) | Zero CPU, zero KRAM; any CD data read **rewinds active CD-DA** |
| Music (while CD streams data/video) | **KING ADPCM** stereo ring | `31468.5 Hz` (rate 0) = 525 samples/field; shares KRAM page |
| Sound effects | **KING ADPCM** resident bank | Packed into one KRAM bank; **never read CD from SFX/input paths** |
| Simple beeps / fallback audio | **HuC6280 PSG** | Zero KRAM, cheap CPU |

**2D vs 3D engine choice:** VDC0/VDC1 are **2D only** (tiles/sprites), and 7 MHz VDC
mode is **341 pixels wide** (not 320; 320-wide games can be adapted by centering them on
VDC). **3D titles should prefer KING**, which is **256 wide only**. **Mixed-mode
graphics is only practical for 2D games.**

**Non-negotiable KRAM boot rule:** write `KING REG.61 = 1` (`king_set_kram_mode()`)
**before any other KING/KRAM access**. Emulators may forgive omitting it; retail BIOS
hands off in 1-Mbit mode where upper KRAM silently misbehaves.

---

## Phase 3: Platform Seams & Core/Port Separation

Keep game logic independent of PC-FX registers, CD I/O, and stdio so modules can be
built and unit-tested on the host when helpful.

Declare coarse-grained seams in one header (e.g. `src/platform/platform.h`):

- **Input:** `platform_input_poll()` — unified button bitmask + optional frame-indexed
  script OR-in for deterministic headless tests.
- **Asset blobs:** `platform_read_blob_slice(id, off, len, dst)` — host stdio vs CD
  DMA/PIO using `lbas.h` (and TOC-first lookup for pressed discs).
- **Save storage:** `platform_storage_read/write(name, buf, len)` — host file vs
  BackupRAM via `<pcfx/filesys.h>` (`pcfx-backup-saves`: always create a per-game
  directory in root, e.g. `/SRAM/MYGAME/SAVE.DAT`, never write loose files into root).
- **Presentation hooks:** `platform_background_request(...)` /
  `platform_text_overlay(...)` returning `1` if hardware presented the layer, `0` to
  fall back to software compositing.
- **Single-source resolution:** define `GAME_WIDTH` / `GAME_HEIGHT` in one header read
  by both C code and offline asset converters.
- **No per-pixel indirection:** call platform seams once per frame, region, or panel —
  never inside pixel/span inner loops.

### When porting an existing codebase or decompilation

Split **per function**, not blindly per file:
1. Run a host syntax-check census (`-fsyntax-only`) first and fix the **single
   highest-fanout blocker** (e.g. a non-standard typedef or compiler extension) before
   touching individual modules.
2. Put mechanical dialect rewrites (pointer/width adjustments, asm-label aliases,
   debug `printf` no-ops) in a reproducible splitter script, not hand edits.
3. Classify each function body for hardware signals (inline asm, MMIO literals,
   coprocessor intrinsics, vendor SDK calls, renderer/audio calls). Keep clean logic
   in `core/`; move hardware-bound code to `<src>_ref/` with a generated gap list so
   the build links early and shows exact remaining porting debt.
4. Keep an explicit ABI/type header mapping source `int`/`long` widths to V810 ILP32.

---

## Phase 4: Vertical-Slice Directory Layout & Build Rules

Use one predictable layout for multi-module projects:

```text
project/
├── Makefile                  # includes scripts/pcfx-rules.mk
├── cdlink.txt                # boot program + append asset packs
├── src/
│   ├── main.c                # boot sequence, state machine, frame loop
│   ├── kram_map.h            # ALL KRAM offsets + _Static_assert overflow checks
│   ├── palette_map.h         # ALL 512 Y8U4V4 palette slice assignments
│   ├── core/                 # portable gameplay, physics, AI, fixed-point math
│   ├── platform/             # PC-FX impl: disp, vdc, king, audio, cd, input, save
│   └── ref/                  # (ports only) original platform reference routines
├── assets/                   # source art, audio, maps (committed or git-ignored raw)
├── tools/                    # offline converters (gfx, maps, audio, packing)
└── tests/                    # host unit tests + headless frame-indexed input scripts
```

Compile-time guards belong in `src/kram_map.h` and `src/palette_map.h`:

```c
_Static_assert(KRAM_BG_END <= 0x40000, "KRAM page 0 overflow");
_Static_assert(KRAM_DATA_END <= 0x40000, "KRAM page 1 overflow");
_Static_assert(PAL_END <= 512, "HuC6261 palette overflow");
```

---

## Phase 5: Strict Vertical-Slice Milestone Order

Never write every subsystem before the first boot. Gate each milestone in
`pcfx-headless` (and verify on retail hardware when timing or DMA is involved):

1. **Boot & Heartbeat:** minimal disc boots, runs `king_set_kram_mode()` (`REG.61 = 1`),
   clears RAM/KRAM, ticks a visible frame counter without hanging.
2. **Display Sanity:** draw test bars / grid / palette ramp on the planned layers;
   verify byte order, resolution, dot clock, unique Tetsu priorities (`0..7`), and
   color words numerically (`pcfx-color-verification`).
3. **Deterministic Input:** wire FX-Pad reading + edge detection and create a
   frame-indexed `commands.txt` script for repeatable headless runs.
4. **Asset Loader:** load one small `APPEND` blob from CD with checksum verification;
   keep CD DMA disarmed (`REG.0B`) after teardown. Confirm TOC-first lookup if the disc
   may be mastered for pressing.
5. **Core Gameplay Loop (no audio yet):** title -> play -> stage clear / game over
   with placeholder or first converted tiles/sprites. Verify fixed-point bounds and
   catch-up step clamping (prevent death-spiral lag loops).
6. **Audio Integration:** resident ADPCM SFX bank first (confirm zero CD reads during
   SFX playback), then CD-DA music (or ADPCM streaming ring if CD must stay active).
   Verify output with `pcfx-headless --wav`.
7. **Save Persistence:** write -> cold reboot -> read back BackupRAM round-trip test
   (`pcfx-backup-saves`: use `<pcfx/filesys.h>` with a per-game directory such as
   `/SRAM/MYGAME/SAVE.DAT`, never root files; verify the `.srm` has `<DIR>` in root).
   If external FX-BMP is not present, fall back straight to internal BackupRAM slots
   without dead-end prompts.
8. **Measure & Optimize (Structural First):** profile with `pcfx-headless-prof`
   (`pcfx-v810-profiling`). Measure per-phase cost (logic, raster/blit, VDC/KING
   upload, audio, wait-vblank). Fix structural bottlenecks (redundant redraws,
   unbatched I/O, catch-up spirals, idle-time stalling, I-cache thrash) before
   micro-optimizing. Do not chase deltas inside the ±3% noise floor.
9. **Parity & Readback Gates (Ports):** run a deterministic logic-parity harness across
   all stage scripts comparing ported logic against the reference build; read back KING
   KRAM against expected maps after dirty-update optimizations; run build-time text-box
   fit assertions; and explicitly list any paths not reached by self-play (e.g., player
   damage/game-over text).

---

## Phase 6: Planning Worksheet (Output This Template First)

When asked to plan a new PC-FX project or port, produce a filled-in version of this
table (replace `<...>` with concrete values; mark unknowns `TBD (verify)` — **never
invent register numbers or asset counts**):

```markdown
### PC-FX Project Plan: <Name>
1. **Output contract:** <W>x<H> (<5|7> MHz, <240p|480i>), target <60|30> fps,
   max sprites/objects, source-to-target aspect mapping.
2. **Layer ownership:**
   - VDC0 BG/SPR: <...>
   - VDC1 BG/SPR: <...>
   - KING BG0..3: <...>
   - RAINBOW: <none | role>
   - Tetsu priorities (unique 0..7, enable bits): <...>
3. **KRAM map (words, max 262,144 per page):**
   - Page 0: <region: words> ... total = <N> / 262,144
   - Page 1: <region: words> ... total = <N> / 262,144
4. **Palette map (entries, max 512 Y8U4V4):**
   - <owner: start..end> ... total = <N> / 512
5. **Audio plan:**
   - Music: <CD-DA | ADPCM ring @ 31468.5/15734.25 Hz | PSG>
   - SFX: <resident ADPCM bank, N words in KRAM page X>
   - CD-DA rewind hazard check: <runtime CD reads allowed? yes/no + mitigation>
6. **Main RAM & disc layout:**
   - Resident code+data+bss estimate vs 2 MB
   - `APPEND` blobs in `cdlink.txt` + load boundaries
7. **Platform seams & offline tools:**
   - `src/platform/` modules + `tools/` converters (gfx, maps, audio, packing)
8. **Milestones & gates (1–8):**
   - Concrete pass criterion + headless command for each gate
9. **Top 3 risks & mitigations:**
   - <risk -> measurement/guard>
```

---

## Red-Flag Anti-Patterns

- **Writing code before fixing the KRAM & palette maps:** guarantees collisions later.
- **Treating emulator success as hardware proof:** always flag timing/DMA/active-display
  writes as emulator-verified vs silicon-verified.
- **Using savestates to verify code fixes:** savestates hold the *old* binary in RAM.
- **Forgetting V810 traps in hand-written `.S`:** `ld.w`/`st.w` silently ignore the
  low 2 address bits; callee-saved registers are `r20..r29` (`r30` is clobbered by
  `MUL`/`DIV`). Always check `irq_disable()` shifts `shr 12` in the linked ELF.
- **Letting SFX or input paths touch the CD drive:** rewinds active CD-DA tracks.
- **Ignoring the 1 KB I-cache and per-field KRAM budget:** profile before optimizing,
  and A/B benchmark cleanly (clean stale `.o`/`.d` files between configs).

## Related

- `pcfx-bringup` · `pcfx-kram-layout` · `pcfx-mixed-mode-graphics` · `pcfx-port-pc98`
- `pcfx-chiptune-convert` · `pcfx-cd-assets` · `pcfx-v810-profiling` · `pcfx-emulator-testing`
