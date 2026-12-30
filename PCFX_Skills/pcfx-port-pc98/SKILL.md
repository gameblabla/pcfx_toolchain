---
name: pcfx-port-pc98
description: Generic playbook for porting NEC PC-9801 / V30 / 8086 / 16-color planar games (action, platformer, strategy, VN) to NEC PC-FX. Covers resolution and aspect mapping (640x400 to 256x240, 341x240/341x480i VDC with centered 320-wide content, or 427x480i 2D mixed-mode), 4bpp planar graphics decoding to HuC6261 Y8U4V4, text-VRAM to VDC mapping, 16-bit code separation, input mapping, audio conversion routing, and vertical-slice verification.
---

# Porting NEC PC-9801 Games to PC-FX

Use this skill alongside `pcfx-project-planning`, `pcfx-mixed-mode-graphics`, and
`pcfx-chiptune-convert` when porting a **PC-9801** game (floppy/HDI/archive assets,
640×400 16-color planar graphics, OPN/OPNA music, 8086/V30/286 logic) to **PC-FX**.

Keep all game-specific offsets, tile tables, and decompression constants inside the
game project's own `tools/` and `src/` — never hardcode one game's layout into shared
tooling.

## Cold-Start Rules (Read First)

1. **Bootstrap first:** run `python3 tools/pc98/pc98_bootstrap.py <game.hdi> <dest> --name <name> --trace-x86` instead of hand-writing FAT/HDI parsers.
2. **Probe unknown archives with `pc98_probe.py` (don't regex-scan blindly):** check `PC98_REPORT.md` or run `python3 tools/pc98/pc98_probe.py work/extracted/`. If `XOR`/`ROL8` leaves `/` in extensions or offsets past `file_size`, check **16-bit word rotations (`ROL16`, `<H`/`>H`)** and verify `offset[i] + size[i] <= offset[i+1] <= file_size` before extracting.
3. **Time-box unknown compression & reach `make cd` fast:** if an archive body isn't a known magic (`LZ\x1A`, EXEPACK), either trace the `.EXE` loader (`disasm_16.py`) or park it and build a **bootable `make cd` vertical slice** first.
4. **Workspace hygiene:** write intermediate extracts to `work/unpacked/` (not `/tmp/`), cap noisy shell dumps with `| head`, and parenthesize Python bitmasks as `(c & 0x7f) + 1`.

---

## 1. Platform Comparison & Mapping Matrix

| Subsystem | NEC PC-9801 (typical 16-color game) | NEC PC-FX target | Mapping decision |
|---|---|---|---|
| **CPU** | V30 / 80286 / 386 (16-bit segments, slow VRAM) | V810 (32-bit flat RISC, 21.477 MHz, 1 KB icache) | Rewrite hot loops in flat 32-bit C / fixed-point; no `float` in hot code |
| **Resolution** | `640×400` (often 2×1 wide-pixel or 16-px tile grid) | `256×240` (5 MHz), `341×240` / `341×480i` VDC-only (7 MHz — **not** 320; center 320-wide art on VDC), or **2D-only** mixed-mode **`427×480i`** (**KING/RAINBOW stay `256` wide only**) | Pick **one** canonical output contract (see §2) |
| **Graphics RAM** | 4 planar 1-bit layers (`B`, `R`, `G`, `E`) | VDC0/1 (4bpp tile/sprite) + KING BG (2/4/8bpp or YUV) | Decode planes offline into chunky or VDC 4bpp tile format |
| **Palette** | 16 colors from 4096 (4-bit R, G, B each: `0..15`) | 512 entries of `Y8U4V4` in HuC6261 | Expand 4-bit channel `c -> c * 17`, then convert via `rgb_to_yuv.py` |
| **Text / HUD** | Separate text VRAM (80×25 / 40×25 ANK/kanji) | Dedicated VDC tilemap layer | Keeps UI sharp & free of software redraws |
| **Audio** | YM2203 (OPN) / YM2608 (OPNA) FM + SSG + ADPCM | CD-DA (Redbook) + KING ADPCM + HuC6280 PSG | Route through `pcfx-chiptune-convert` |
| **Storage** | Floppy disk images (`.fdi`/`.d88`/`.hdm`) or archives | Boot program + `APPEND` blobs in `cdlink.txt` | Unpack offline; keep CD idle during CD-DA gameplay |
| **Input** | Keyboard matrix + optional PC-98 mouse | FX-Pad (buttons + D-pad) + PC-FX mouse | Map actions once in `platform_input_poll()` |

---

## 2. Resolution & Aspect-Ratio Strategy

A PC-98 `640×400` screen does **not** fit 1:1 into `256×240` or `341×240`. Remember:
**7 MHz VDC mode is `341` pixels wide (not `320`)**, **KING and RAINBOW are `256` wide
only**, and **VDC is 2D only** (so **3D titles should prefer KING**, and **mixed-mode
graphics is only practical for 2D games**). Choose the mapping strategy upfront and put
the scale constants in **one shared header**:

1. **Active-playfield crop + camera scroll (best for action / platformers):**
   - Many PC-98 action games already render a playfield smaller than 640×400 (with a
     status bar or border). Measure the true playfield pixel dimensions first.
   - If the artwork uses 2:1 horizontal doubling or wide 16×16 / 32×16 cells, halve X
     (`640 -> 320` centered inside the **`341`-wide** 7 MHz VDC active area — never
     assume a `320`-wide KING framebuffer!) and crop or scroll Y (`400 -> 240`, or fit
     HUD into the bottom strip on a separate VDC layer).
2. **2× horizontal / integer-or-filtered vertical downscale (best for full-screen stills & UI):**
   - `640×400 -> 320×200` centered inside `341×240` on VDC (with side margins and a
     20-px top/bottom margin or HUD bar). Preserves exact aspect proportions with zero
     horizontal blur. For KING/RAINBOW stills, target **`256` wide** (not `320`).
3. **Mixed-mode `427×480i` presentation (2D only; 7 MHz 1024-tick mixer grid):**
   - **VDC-only `341×480i`:** in 7 MHz mode, VDCs natively reach **`341` pixels wide**
     (`341×480i`; center `320`-wide content inside `341`), while **KING and RAINBOW
     remain `256` wide only** (`256×240` / `256×480i`).
   - **Mixed-mode `427×480i`:** in 7 MHz mode, the HuC6261 mixer runs on a **1024-tick
     grid**: a **VDC dot is 3 ticks** (341 dots) and a **KING/RAINBOW dot is 4 ticks**
     (256 dots). Because `lcm(3, 4) = 12`, leaving transparent pixels on the upper layer
     so the lower layer shows **through** lets the color change at **6 uneven places per 12 ticks**
     (`0 3 4 6 8 9`; "427" is just the mode's name). Practical for **2D games only**.
   - Paired with **480i interlaced fields** (each field draws its own 240 lines and its
     own half of each sprite), this preserves PC-98 `640×400` artwork far more faithfully
     than crushing `400` lines down to `240`.
   - **Stills and scrolling scenery need different converters.** Stills: `pcfx-mixed-mode-graphics`
     Recipe E and `examples/1024x480_example`. Scrolling stages: `pcfx-mixed-mode-scrolling` before
     writing the tile converter (4 KING phases, KING colour changes only behind opaque VDC dots, checked over
     every map); converting tiles as small stills shimmers on a console.
   - The VDCs start 6 dots (18 ticks) left of KING's dot 0: one constant, no other correction.
   - Also check `320×400` centered in `341×480i` on VDC when you prefer integer 2:1
     horizontal sampling without the mixed-grid composite.
4. **Coordinate invariant:** keep game physics and hitboxes in the **original logical
   coordinate space** (or fixed-point scaled equivalent) and convert only at sprite /
   camera submission time so gameplay feel never drifts.

---

## 3. Decoding PC-98 4bpp Planar Graphics

### 3a. Extracting PC-98 `.hdi` (Anex86) Hard Disk Images

**Use the one-command bootstrap first** (`tools/pc98/pc98_bootstrap.py`):

```sh
python3 tools/pc98/pc98_bootstrap.py game.hdi my_port --name my_port --trace-x86
```

It creates the PC-FX project template, extracts `.hdi`/`.fdi`/`.hdm`, unpacks any
`LZ\x1A` or EXEPACK executables, scans for MIDI/S98/VGM/PMD cues (carving embedded
Standard MIDI Files into `work/midi/`), optionally traces x86-16 entry points via
`tools/pc98/recomp/disasm_16.py`, and writes `PC98_REPORT.md` + `PC98_REPORT.json`.
For individual steps, use `tools/pc98/pc98_disk_extract.py` (stdlib only) or
`tools/pc98/pc98_gfx_tool.py` (`decode-planar`, `expand-pal4`, `scale2x`). For
headless PC-98 reference runs and audio capture, use the `vendor/pc98hle_emu` submodule.

If writing a custom parser, do **not** spend multiple turns probing `.hdi` files with
ad-hoc byte scans. An Anex86 `.hdi` image has a standard **little-endian header**
followed by a raw PC-98 partitioned disk image (commonly `512` or `1024` bytes/sector):

| Offset | Size | Field |
|---|---|---|
| `0x04` | `u32` | `hdd_type` |
| `0x08` | `u32` | `header_size` (typically `0x1000` / `4096`) |
| `0x0C` | `u32` | `hdd_size` (raw image size in bytes) |
| `0x10` | `u32` | `sector_size` (`512` or `1024`, occasionally `256`) |
| `0x14` | `u32` | `sectors_per_track` |
| `0x18` | `u32` | `heads` |
| `0x1C` | `u32` | `cylinders` |

Read the header first, jump to `header_size`, then locate the PC-98 partition's
**BPB** (either right at `header_size` for a superfloppy, or at a cylinder-aligned
offset such as `cyl * heads * spt * sector_size`, often listed in the PC-98 IPL
partition table at `header_size + sector_size` / `+0x200`). Verify a candidate BPB
by checking:

```python
import struct

hdr = open(hdi_path, "rb").read(0x20)
_, hdd_type, hdr_size, hdd_size, sec_size, spt, heads, cyls = struct.unpack("<8I", hdr)
img = open(hdi_path, "rb").read()[hdr_size:]

def valid_bpb(buf, off):
    if off + 36 > len(buf):
        return None
    bps, spc, res, nfats, nroot, tot16, media, spf = struct.unpack_from("<HBHBHHBH", buf, off + 11)
    if bps not in (256, 512, 1024) or spc not in (1, 2, 4, 8, 16, 32, 64):
        return None
    if nfats not in (1, 2) or nroot == 0 or spf == 0:
        return None
    fat_off = off + res * bps
    if fat_off + 2 > len(buf) or buf[fat_off] < 0xF0 or buf[fat_off + 1] != 0xFF:
        return None
    root_off = fat_off + nfats * spf * bps
    data_off = root_off + ((nroot * 32 + bps - 1) // bps) * bps
    return {"part_off": off, "bps": bps, "spc": spc, "res": res,
            "nfats": nfats, "nroot": nroot, "spf": spf,
            "fat_off": fat_off, "root_off": root_off, "data_off": data_off}
```

Once `valid_bpb()` matches, `mtools` (`MTOOLS_SKIP_CHECK=1 mdir -i img@@<hdr_size+part_off> ::`)
or a 20-line FAT12/FAT16 cluster walker extracts every file in one step. Sanity-check
the extraction immediately against known root files (`IO.SYS` / `MSDOS.SYS` /
`COMMAND.COM` sizes and readable `CONFIG.SYS` / `AUTOEXEC.BAT`).

### 3b. Bitplane Layout & Palette Expansion

PC-98 16-color graphics store each 8-pixel horizontal byte across **4 separate bitplanes**
(commonly ordered `B` = bit 0, `R` = bit 1, `G` = bit 2, `E` = bit 3, MSB = leftmost
pixel). Always verify plane order against a known reference screenshot before batch
converting!

```python
def decode_pc98_row_8px(b, r, g, e):
    """Return 8 palette indices (0..15) from one byte of each plane."""
    out = []
    for bit in range(7, -1, -1):
        idx = (
            ((b >> bit) & 1)
            | (((r >> bit) & 1) << 1)
            | (((g >> bit) & 1) << 2)
            | (((e >> bit) & 1) << 3)
        )
        out.append(idx)
    return out
```

**Palette expansion trap:** PC-98 analog 16-color palettes use **4 bits per channel**
(`0..15`). Never pass `0..15` directly to an 8-bit RGB->YUV converter (the picture will
be nearly black!). Expand each channel linearly:

```python
r8, g8, b8 = r4 * 17, g4 * 17, b4 * 17
```

Then convert to HuC6261 `Y8U4V4` using `PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py` and
verify numerically with `pcfx-color-verification`.

**A game that changes its palette while it runs** (fades, lightning, day and night) writes 0GRB words to the PC-98's palette
ports. Do not search on the V810: look the word up in a table of all 4096, made offline (8 KB):

```sh
python3 tools/pc98/pc98_gfx_tool.py pal-table build/pc98_yuv.h     # static const unsigned short PC98_YUV[4096]
```

All `tools/pc98` converters make legal colours only. PC-98 art is full of strong reds and pale skin, where
illegal ones smear on a CRT; `--illegal` (or `ILLEGAL_COLORS=1` in make) is for LCD-only releases and warns.

### Where converted assets go on PC-FX

- **Tiles & sprites (16-color):** pack directly into HuC6270 4bpp format (8 words of
  plane 0/1, then 8 words of plane 2/3 per 8×8 cell). Share palettes carefully inside
  the 16-color palette banks.
- **256-color / rich layered backgrounds:** combine multiple PC-98 16-color layers or
  dithered/animated art into KING BG0 (8bpp indexed) or **dual-VDC** 256-color mode
  (see `pcfx-mixed-mode-graphics`).
- **Title screens / cutscenes / full-screen stills:** convert offline to KING 8bpp or
  RAINBOW YUV/DCT (`pcfx-2d-picture`, `pcfx-rainbow`). Do **not** decode planar PC-98
  images on the V810 at runtime unless loading time is tiny and KRAM is tight.

---

## 4. Separating Original Game Logic from PC-98 Hardware

When working from disassembly, a decompilation, or a clean-room reference:

1. **Eliminate segmented addressing early:** replace `ES:DI`, `DS:SI`, and far-pointer
   math with flat array indices or `const uint8_t *` pointers.
2. **Isolate DOS / PC-98 BIOS / GDC calls** behind `src/platform/platform.h`:
   - `int 21h` file I/O -> offline-unpacked `APPEND` blob reads (`platform_read_blob_slice`).
   - GDC / VRAM writes -> dirty-tile / dirty-column upload queues drained during blanking.
   - Text VRAM writes -> VDC HUD/dialog tilemap updates.
   - PIT / V-SYNC (`0x0060` / `0x00A0` polling) -> Tetsu raster counter (`pcfx-frame-timing`).
   - OPN/OPNA port writes (`0x0188..0x018F`) -> semantic `audio_play_bgm(id)` /
     `audio_play_sfx(id)` calls.
3. **Preserve original timing semantics:** PC-98 games commonly run at ~56.4 Hz (31 kHz /
   24 kHz monitors) or fixed frame-dividers. Decide explicitly whether to keep a fixed
   logic step (e.g. 60 Hz with slight speed delta, or accumulator) and document it.
4. **Watch V810 alignment & integer widths:** PC-98 8086 code expects 16-bit `int` and
   unaligned word reads. On V810, `int` is 32-bit and `ld.w`/`st.w` **silently ignore
   the low 2 address bits** — use `uint16_t`/`int16_t` for packed structs and never cast
   arbitrary byte offsets to `uint32_t *`.

---

## 5. Offline Asset Pipeline Checklist

Build a single `tools/convert_all.py` (or `Makefile` target) driven by manifests:

1. Extract raw files from source disk/archive into a git-ignored `build/extracted/`.
2. Decode 4bpp planar graphics + palettes; write reference PNGs to inspect visually
   before packing for PC-FX.
3. Pack tiles/sprites (deduplicating identical 8×8 cells if VRAM is tight), build
   tilemaps/BATs, and emit C headers with explicit counts and bounds.
4. Convert BGM & SFX via `pcfx-chiptune-convert` (`tools/audio/chiptune_convert.py`).
5. Emit `cdlink.txt` `APPEND` entries and let `scripts/pcfx-rules.mk` generate `lbas.h`.

---

## 6. Vertical-Slice Porting Order

1. **Unpack & preview:** extract one stage background, one sprite sheet, and one BGM
   track; confirm PNGs and WAV match the PC-98 original.
2. **PC-FX boot + single still:** display the converted stage backdrop with verified
   `Y8U4V4` palette words (`pcfx-color-verification`).
3. **Scrolling + HUD:** put the tilemap/scenery on KING or VDC0 and crisp HUD text on
   a separate VDC layer; measure upload cost (`pcfx-v810-profiling`).
4. **Player sprite & controls:** load player frames, map FX-Pad buttons, add camera
   scroll and tile collision.
5. **Enemies, items, stage state machine:** port core logic cleanly with fixed-point
   math and deterministic frame-indexed test inputs.
6. **Audio:** pack SFX into one resident KRAM ADPCM bank; add BGM as CD-DA (or ADPCM
   ring if streaming data during gameplay).
7. **Cutscenes / boss / ending / save:** wire remaining scenes and BackupRAM save
   (`pcfx-backup-saves`: store inside `/SRAM/<GAME>/` or `/CARD/<GAME>/`, never in root).

---

## Red-Flag Anti-Patterns

- **Trying to blit a full `640×400` software framebuffer every frame:** wastes KRAM
  bandwidth and destroys frame rate. Use hardware layers + dirty-column/dirty-tile
  updates.
- **Forgetting `c4 * 17` palette expansion:** produces dark/muddy images that look like
  a YUV bug.
- **Leaving source palette index `0` as a visible color (black/dark green/smoke):** PC-FX
  treats index `0` as transparent during compositing, turning opaque backgrounds and FX
  into holes showing layers behind. Remap index `0` offline (`pcfx-yuv-palette`).
- **Narrow 1-line-high PC-98 fonts in 480i:** shimmer on interlaced output and read cramped
  on PC-FX dot clocks. Redraw with 2-line-high strokes/bold outlines and assert at build
  time that every dialogue/message fits its box (`pcfx-frame-timing §8`).
- **Assuming every PC-98 archive/tile format has the same plane order:** always verify
  `B/R/G/E` vs `R/G/B/E` against a screenshot of a known colorful tile.
- **Calling CD reads for SFX or mid-stage data while CD-DA plays:** rewinds the music.
  Audit every stage script and pack/co-locate stage blobs for fast transitions
  (`pcfx-cd-assets §3`).
- **Spending turns hand-guessing `.hdi` FAT offsets:** read the Anex86 header and scan
  for a valid BPB (`fat[0] == media && fat[1] == 0xFF`) once (§3a).
- **Accepting a partial archive decryption (`/` in extensions or bogus `0x01xxxxxx` offsets):**
  if a byte-wise transform (`XOR` / `ROL8`) makes filenames *almost* readable but leaves
  dots as slashes or offsets larger than the archive, immediately test **16-bit word
  rotations (`ROL16`, `<H` and `>H`)** and cross-byte shifts. Never extract entries until
  the header string is clean and `offset[i] + size[i] <= offset[i+1] <= file_size`.
- **Spending 5+ turns blindly guessing an unknown compressor (LZSS/RLE):** run
  `tools/pc98/pc98_probe.py` first. If the body isn't a known magic (`LZ\x1A`, EXEPACK),
  either trace the game's `.EXE` loader routine (`disasm_16.py`) or park the asset as a
  best-effort decode and reach a **bootable `make cd` vertical slice** first, then return.
- **Operator-precedence bugs in quick probe scripts:** in Python, `+` binds tighter than
  `&` (`c & 0x7f + 1` parses as `c & 0x80`). Always parenthesize `(c & 0x7f) + 1`, and
  extract intermediate blobs into `work/unpacked/` rather than `/tmp/`.
- **Bloating context with huge hex/ls dumps during long runs:** cap shell probe output
  with `| head` or concise summaries so context stays lean and local decode stays fast.
- **Swapping `king_set_bg_size` arguments or KRAM byte order:** signature is
  `king_set_bg_size(bg, height, width, sub_height, sub_width)` (height **before** width);
  for 8bpp KRAM, the left/even-x pixel is the **high** byte (`pcfx-king-framebuffer §2`).
- **Leaving a solid-color placeholder PNG in the preview folder once game files are
  extracted:** decode and inspect at least one real game asset before wiring the PC-FX
  player so the pipeline is proven end-to-end.
- **Grepping `scripts/pcfx-rules.mk` repeatedly for CD blobs:** use `APPEND` in the
  project `Makefile` and read `pcfx-cd-assets` for `lbas.h` / `BINARY_LBA_*` rules.
- **Hardcoding magic offsets from a single game inside shared skills/tools:** put
  format parsers inside the game repo's `tools/` directory.

## Related

- `pcfx-project-planning` · `pcfx-mixed-mode-graphics` · `pcfx-chiptune-convert`
- `pcfx-vdc-tiles-sprites` · `pcfx-king-framebuffer` · `pcfx-yuv-palette`
- `pcfx-color-verification` · `pcfx-cd-assets` · `pcfx-frame-timing`
- Other (non-PC-FX graphics restoration & authoring): `codex-drawing-playbook` ·
  `svg-patch-inpaint` · `procedural-atmosphere` · `pixel-warp-blend` ·
  `sprite-cutout-compose` · `video-optical-restore`
