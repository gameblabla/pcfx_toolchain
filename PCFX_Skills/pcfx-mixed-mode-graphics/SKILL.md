---
name: pcfx-mixed-mode-graphics
description: Architecture guide for combining PC-FX's multiple video engines in one frame — HuC6272 KING (BG0..3, bitmap, affine), dual HuC6270 VDCs (tiles, sprites, 256-col dual mode), HuC6271 RAINBOW (YUV/DCT stills & FMV), and HuC6261 Tetsu (unique priorities, enable bits, chroma key, shared 512-entry Y8U4V4 palette). Covers layer recipes, KRAM/VRAM partitioning, blanking-safe updates, and verification.
---

# Mixed-Mode Graphics on PC-FX

The PC-FX shines when you **combine** its video engines instead of forcing one
software framebuffer to draw everything. The HuC6261 (Tetsu) composites:

- **VDC0** (HuC6270 #0): 128 KB VRAM, 16-color tilemap (BG) + 16-color sprites (SPR)
- **VDC1** (HuC6270 #1): 128 KB VRAM, 16-color tilemap (BG) + 16-color sprites (SPR)
- **KING** (HuC6272): up to 4 background planes (`BG0..BG3`: indexed 2/4/8bpp, direct
  YUV 64K/16M, or BG0 affine rotation), all sharing **one** KRAM page
- **RAINBOW** (HuC6271): YUV/DCT video stream fed via KING SCSI/CD DMA

Read this skill before designing a screen that uses more than one engine.

> **2D vs 3D & width constraint:** VDC0/VDC1 are **2D only** (tiles/sprites: `256` wide
> at 5 MHz, **`341` pixels wide** at 7 MHz — **not** 320; 320-wide games must be centered
> inside 341). **KING and RAINBOW are `256` wide only** in both 5 MHz and 7 MHz modes.
> Consequently, **mixed-mode graphics is only practical for 2D games**; **3D titles
> should prefer KING** (`256` wide).

---

If a scrolling or rotated BG0 goes black at the map edge, check KING 0x16
bit 0 and the subscreen before changing layer priorities. Endless mode tiles
BG0SUB outside BG0. See [pcfx-affine-floor] §1 for size and BAT/CG setup.

## 1. Engine Capabilities & Tradeoffs

| Engine | Best role | Resolution / format | Memory home | Per-frame cost |
|---|---|---|---|---|
| **VDC0 / VDC1 BG** | Crisp 2D tilemaps, HUD, dialog, parallax | 8×8 4bpp tiles (16 cols/group); 256 (5 MHz) / **341** (7 MHz) wide | 128 KB VRAM each | Very low (hardware scroll + dirty tiles) |
| **VDC0 / VDC1 SPR** | 2D player, enemies, bullets, cursor, portraits | 4bpp sprites (16×16..32×64); 256 (5 MHz) / **341** (7 MHz) wide | Shared in 128 KB VRAM | Very low (SATB DMA in vblank) |
| **KING BG0..3** | Large bitmap, 256-col scenery, parallax, mode-7 floor, **software 3D** | **256 wide only**; 2/4/8bpp indexed, 64K/16M YUV, affine | **One** KRAM page (262,144 words) | Medium–high if CPU redraws every frame |
| **RAINBOW** | Full-screen anime/painted art, sky, FMV | **256 wide only**; YUV/DCT 16-line macroblock strips | Streamed via KING SCSI/CD DMA | Low CPU, consumes DMA & KRAM bandwidth |

---

## 2. Proven Mixed-Mode Recipes

Pick the simplest recipe that meets your output contract:

### Recipe A: Dual-VDC Action / Platformer / Shmup + KING Backdrop or Floor
- **VDC0:** foreground playfield tiles + gameplay sprites.
- **VDC1:** HUD/status bar, secondary parallax layer, or extra sprites/portraits.
- **KING BG0:** rich 8bpp/256-col distant background (or affine ground plane; see
  `pcfx-affine-floor`).
- **Tip for dual-VDC streaming:** when writing tile updates to both VDC0 (`0x404`) and
  VDC1 (`0x504`), interleave alternating `out.h` writes using 32-bit `ld.w` + `shr 16`
  (`both_write` in `pcfx-vdc-tiles-sprites §2`). Stage animation frames in free VRAM
  rings to avoid tearing.

### Recipe B: Scrolling KING Scenery + VDC Sprites/HUD (High-Color 2D)
- **KING BG0 (8bpp indexed, or 4bpp for tight KRAM):** detailed scrolling world art;
  update **only newly exposed columns/rows** (dirty-column streaming, see
  `pcfx-v810-performance`) instead of redrawing the whole screen.
- **VDC0 SPR:** characters, projectiles, effects (zero overdraw into KRAM!).
- **VDC0 BG (or VDC1 BG):** crisp status bar, dialog box, score/timer overlay.
- **Why it works:** scenery gets 256 colors (or smooth multi-shade art), while sprites
  and text stay 60 fps cheap and never corrupt the background buffer.

### Recipe C: RAINBOW Still / Cutscene / Sky + KING/VDC Overlay
- **RAINBOW:** rearmost layer (`priority = 0` or lowest unique priority). Decode at
  least **one field before enabling** the plane (unfed HuC6271 shows garbage on
  hardware). Re-arm every field (`KING REG.40..44`).
- **KING BG0 (8bpp) or VDC0 BG:** middle/foreground layer with palette index `0`
  transparent so RAINBOW shows through.
- **VDC0/1 SPR & BG:** UI text, portraits, sprites on top.

### Recipe D: Software 3D Viewport + Hardware HUD / Floor
- **KING BG0:** 8bpp or 16bpp Y8U4V4 work frame uploaded by row extents (see
  `pcfx-3d-pipeline`, `pcfx-3d-rasterizer`).
- **VDC0/1:** HUD, gauges, reticle, dialog overlays drawn outside the software raster.
- **Optional:** affine floor on a separate band/layer (`pcfx-affine-floor`).

---

## 3. HuC6261 (Tetsu) Priority & Mixing Rules

These three rules catch most black-screen and wrong-order bugs:

1. **Every enabled plane MUST have a unique priority (`0..7`).**
   ```c
   /* Arguments: vdcbg, vdcspr, bg0, bg1, bg2, bg3, rainbow */
   tetsu_set_priorities(7, 6, 5, 4, 3, 2, 1);
   ```
   Do **not** assign the same priority number to two active planes.
2. **Priority `0` is the BOTTOM of the stack — it does NOT hide a plane.**
   To hide a layer, clear its **enable bit** in `tetsu_set_video_mode(...)` (and for
   RAINBOW, also stop the decoder with `REG.40 = 0`).
3. **Chroma-key trap:** `tetsu_init()` writes `R0A..R0C` with max `<` min, which
   **disables** HuC6271 chroma keying so every RAINBOW pixel is opaque. Place RAINBOW
   behind layers that use index-0 transparency, or explicitly program valid `min <= max`
   Y/U/V key bounds.

### Recipe E: Wide `427×480i` Mixed-Mode High-Resolution Composite (1024-Tick Grid)
How the extra horizontal detail (the mode is called "427" here, see below) works on the HuC6261 mixer
(per `vendor/pcfxemu/docs/README_HUC6261_TIMING_V3.md` and `C6261.WRI §2.6–2.7`):

- **The 1024-tick mixer grid:** in **7 MHz dot-clock mode**, the HuC6261 composes on a
  **1024-clock (tick)** horizontal grid (21.477 MHz reference).
  - **1 VDC dot = 3 mixer ticks** → **`341` pixels wide** (not `320`; `320`-wide games
    can be adapted by centering them within the 341-wide VDC active area). `341×480i` is
    directly feasible on the VDCs when Tetsu is set to interlaced.
  - **1 KING / RAINBOW dot = 4 mixer ticks** → **`256` pixels wide only** (`256×240` or
    `256×480i`, never `320` wide, even in 7 MHz mode).
- **How much detail:** `lcm(3, 4) = 12` mixer ticks. VDC dots step at `0, 3, 6, 9` and KING
  dots at `0, 4, 8`, so the color can change at **6 places** in 12 ticks: `0 3 4 6 8 9`
  (512 a line), **unevenly spaced** 3, 1, 2, 2, 1, 3 ticks apart and not independent of each other.
  `427` is only this mode's name in these skills: an earlier version counted 5 places. Neither number is a
  framebuffer width; judge the encoder by its error against the source, not by a dot count.
- **How to unlock it:** place a **transparent pixel line/pattern** on the upper-priority
  layer (VDC over KING, or KING over VDC) so the lower layer shows **through** between
  the upper layer's dot edges. Combine with **480i interlaced fields** (each field carries
  its own 240 lines + its own half of each sprite) for **`427×480i`** effective detail
  on high-res `640×400` ports.
- **Stills only, as it stands.** `examples/1024x480_example` is a valid model for a picture
  that does not move. If mixed scenery **scrolls**, read `pcfx-mixed-mode-scrolling` first: it needs
  four KING pictures 1 tick apart *and* art made under one more rule (each change of KING's colour behind
  an opaque VDC dot). Art made for stills shimmers on a console when it is scrolled.
- **Where the VDCs start:** with `vdc_init_7MHz()`'s timing, VDC dot `v` begins at mixer tick
  `3v - 18`, 6 VDC dots left of KING's dot 0. That is the "+18" of pcfxemu's
  `README_HUC6261_TIMING_V3.md`. Take it out **once**, as a scroll of -6 dots or as `VDC_ORIGIN = -18` in the
  encoder. Console captures (2026-12-10, and a phase test disc on 2026-12-27) show no
  further offset: within 0.01 tick of pcfxemu. Do not correct for it twice.
- **Hardware limitation — combined VDC priority:** Tetsu combines **both VDCs before
  priority selection**, exposing only **one** `vdcbg` priority and **one** `vdcspr`
  priority. You **cannot** sandwich a KING layer *between* VDC0 sprites and VDC1 sprites.
- **KRAM bandwidth tradeoff:** a 256-color KING layer consumes more fetch slots than a
  16-color (4bpp) layer, slowing CPU KRAM writes during active display
  (`pcfx-v810-performance §2.1`). Keep `16-color` vs `256-color` measured against your
  field budget.
- **Hardware verification note:** `1024` is the mixer grid, **not** an independently
  addressable framebuffer width. The layer origin and the alignment of all four scroll phases are
  console-confirmed (2026-12-27). The 7 MHz mode-3 half-dot shift polarity (assumed 1.5
  mixer ticks in `pcfxemu`) is **emulator only**.

Always keep the **dot clock** consistent between Tetsu and both VDCs (`5 MHz` = 256 px
wide on both VDC and KING, `7 MHz` = **341-dot** VDC grid — not 320, center 320-wide
games — while KING/RAINBOW remain **256 wide only**, or `~427` effective mixed-mode for
**2D games**). Mismatched dot clocks distort scaling or clip the edge.

---

## 4. Partitioning the Shared 512-Entry Y8U4V4 Palette

All indexed planes share **one** 512-entry HuC6261 palette (`0..511`). Direct-YUV modes
(KING 64K / 16M, RAINBOW) bypass it. Assign non-overlapping slices in `src/palette_map.h`
and guard with `_Static_assert`:

Example layout (adjust to fit your project):

```c
/* palette_map.h — total must stay <= 512 */
#define PAL_KING_BG0_BASE   0     /* 256 entries: 0..255   (8bpp scenery/bitmap) */
#define PAL_VDC0_BG_BASE    256   /* 128 entries: 256..383 (8 groups of 16 cols) */
#define PAL_VDC0_SPR_BASE   384   /* 128 entries: 384..511 (8 groups of 16 cols) */
/* Or reserve 64 entries each for VDC0 BG/SPR + VDC1 BG/SPR when dual-VDC is active */
_Static_assert(PAL_VDC0_SPR_BASE + 128 <= 512, "HuC6261 palette overflow");
```

Note: `tetsu_set_vdc_palette(bg_base, spr_base)` selects palette offsets in hardware
units — verify the exact shift/unit against `vendor/libgamefx/src/tetsu.S` and
`pcfx-2d-picture` before hardcoding offsets.

---

## 5. KRAM & Blanking-Safe Updates

- **All KING BGs live on ONE KRAM page.** Route CD-DMA / ADPCM / RAINBOW onto the
  other page whenever possible (`king_set_kram_pages(scsi, bg, rainbow, adpcm)`).
- **Space KING microprogram free slots apart** (e.g. slots 3 & 7 instead of 6 & 7,
  HuC6272 §3.6.7 4)(A)) when KRAM writes compete with display fetch — see
  `pcfx-v810-performance §2.1`.
- **Update immediate-effect registers only in blanking (raster `262`, `0..21`) or with
  the microprogram stopped (`MPSW=0`):**
  - `KING REG.10` (BG format): only while `MPSW=0`.
  - `KING REG.0F` (KRAM page bits): only in blanking or `MPSW=0`.
  - HuC6261 palette RAM writes: stage in RAM, flush during blanking to avoid visible
    snow/noise bands on real hardware.
- **Keep bulk KRAM/VDC writes interrupt-atomic** if any IRQ handler touches KING or
  VDC address/select registers.
- **Avoid full KING redraws for small window/band changes:** update only dirty columns
  or rows, and skip empty words via bitmasks (`pcfx-v810-performance`).

---

## 6. Verification Checklist

1. Toggle each plane's enable bit one at a time in a debug build to prove every layer
   actually comes from the expected engine (and no plane is hidden under another).
2. Confirm zero duplicate priorities in your `tetsu_set_priorities(...)` call.
3. Verify palette entries numerically against screenshots (`pcfx-color-verification`).
4. Check KRAM page collisions with `pcfx-headless-prof` (`PROFILE=1`, expect `0`
   exact same-field collisions).
5. Flag any mid-raster register writes, palette flushes, or RAINBOW arming as requiring
   retail-hardware validation (`pcfx-emulator-testing §7`).

## Related

- `pcfx-mixed-mode-scrolling` (this grid in motion: phases, art rule, fields, checker)
- `pcfx-vdc-tiles-sprites` · `pcfx-king-framebuffer` · `pcfx-2d-picture`
- `pcfx-rainbow` · `pcfx-kram-layout` · `pcfx-yuv-palette`
- `pcfx-color-verification` · `pcfx-palette-transitions` · `pcfx-v810-performance`
