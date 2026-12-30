# Generic PC-98 Offline Tools

Reusable, game-agnostic helpers for inspecting PC-9801 disk images and converting
4bpp planar graphics for PC-FX ports. No game-specific offsets or formats are
hardcoded here.

## One-Command Bootstrap (`pc98_bootstrap.py`)

Creates a PC-FX project template, extracts any `.hdi`/`.fdi`/`.hdm`, unpacks
generic `LZ\x1A` and EXEPACK files, scans for MIDI/S98/VGM/PMD cues (carving any
embedded Standard MIDI Files into `work/midi/`), and writes `PC98_REPORT.md` +
`PC98_REPORT.json`:

```sh
python3 tools/pc98/pc98_bootstrap.py game.hdi my_port --name my_port --trace-x86
```

## `pc98_disk_extract.py` (stdlib only)

Inspects and extracts FAT12/FAT16 filesystems from Anex86 `.hdi`, `.fdi`, and
headerless `.hdm`/`.raw` images:

```sh
python3 tools/pc98/pc98_disk_extract.py info game.hdi
python3 tools/pc98/pc98_disk_extract.py ls game.hdi
python3 tools/pc98/pc98_disk_extract.py extract game.hdi -o build/extracted
```

Automatically prints an extension inventory (`EXE`, `COM`, data/art/music packs)
after listing or extracting.

## `pc98_gfx_tool.py`

Handles common PC-98 graphics tasks:

```sh
# Expand a 48-byte 4-bit RGB (0..15) palette via c*17 -> HuC6261 Y8U4V4
python3 tools/pc98/pc98_gfx_tool.py expand-pal4 palette_16.bin

# All 4096 PC-98 colours (0GRB) as a C table, for games that change their palette while they run
python3 tools/pc98/pc98_gfx_tool.py pal-table build/pc98_yuv.h

# Decode a raw 4bpp planar bitmap (B,R,G,E plane order by default)
python3 tools/pc98/pc98_gfx_tool.py decode-planar image.bin out.png --width 640 --height 400 --pal palette_16.bin

# EPX / Scale2X upscale a PNG or an entire folder of PNGs
python3 tools/pc98/pc98_gfx_tool.py scale2x art/png art/epx
```

Colours are legal (red, green and blue in 0..255) unless `--illegal` or `PCFX_ILLEGAL_COLORS=1` is given: those
smear on CRTs, so it is for LCDs and upscalers only.

## `pc98_music_scan.py` (stdlib only)

Scans extracted PC-98 directories/archives for music files and embedded
**MIDI (`MThd`)**, **S98**, **VGM**, and **PMD** cues, carves embedded Standard
MIDI Files out of pack/archive blobs, and inspects standalone PMD (`.M`/`.M2`/`.MZ`)
headers:

```sh
# Scan an extracted directory (add --include-strings for PMD/PMDB2/PMD86 driver cues)
python3 tools/pc98/pc98_music_scan.py scan build/extracted --include-strings

# Carve embedded Standard MIDI Files from an archive/pack
python3 tools/pc98/pc98_music_scan.py extract-midi data.pak -o build/midi

# Inspect a standalone PMD module header
python3 tools/pc98/pc98_music_scan.py pmd-info BGM01.M
```

Once rendered to lossless WAV (e.g. `pmdwin` / `fmplayer` / `vgm2wav` / `fluidsynth` +
SoundFont), feed the WAVs into `tools/audio/chiptune_convert.py` (`pcfx-chiptune-convert`).

## Probing, Packing & Pre-Build Lint

- **`pc98_probe.py TARGET... [--json out.json]`** (stdlib only) — inspects unknown
  `.HDF`/`.LDF`/`.PAK`/`.DAT` binaries: Shannon entropy, magic signatures, monotonic
  `u16`/`u32` offset-table candidates, fixed-stride ASCII filename directory tables,
  generic header obfuscation hints (`XOR`/`ROL8`/`ROL16` LE & BE/`NOT`) with decoded
  header preview and directory-table detection, ASCII strings, and common planar sizes.
  Prioritizes largest files under `--limit`.
- **`pc98_gfx_sweep.py RAW OUT.png [--widths 64,128,256,320,640] [--orders BRGE,RGBE]`** —
  renders a contact sheet across candidate widths, plane orders, and planar vs
  row-interleaved layouts to identify unknown 4bpp art quickly.
- **`pc98_pack_assets.py IMAGE OUT_DIR [--prefix ASSET]`** — packs a PNG into a
  sector-aligned 480i 8bpp KING `assets.pak` (240 + 16 gap + 240, even pixel high byte)
  plus `assets_meta.h` with `Y8U4V4` palette (index 0 transparent, neutral greys snapped).
- **`pcfx_lint.py [PROJECT_DIR] [--strict]`** — static checker catching swapped or
  1024-wide `king_set_bg_size`, duplicate `tetsu_set_priorities`, unaligned `(u32*)`
  casts, wrong KRAM byte-order comments/code, and solid-color placeholder PNGs.

## Shared C Helpers & Port Template

- **`examples/pc98-common/`** — header-only `pcfx_mixed_480i.h`, `pcfx_cd_pak.h`,
  and `pcfx_platform.h`.
- **`examples/pc98-port-template/`** — bootable 7 MHz 480i starter used by
  `scripts/new-project.sh --template pc98-480i` and `pc98_bootstrap.py`.

## Generic Unpackers & Audio Helpers (stdlib only)

- **`exepack.py IN.EXE OUT.bin`** — unpacks Microsoft EXEPACKed 16-bit DOS/PC-98 executables and prints `CS:IP`, `SS:SP`, and relocation count.
- **`unlz.py IN OUT` / `unlz.py --dir INDIR OUTDIR`** — unpacks Okumura LZSS (`"LZ\x1A"`) streams (common for `.COM` modules and `.M`/`.M2` songs).
- **`trim_wav.py IN.wav OUT.wav`** — trims leading silence and trailing silence (< -45 dB RMS) from 16-bit stereo WAVs with a 1.5 s fade-out.

## Static Recompilation Helpers (`tools/pc98/recomp/`)

- **`disasm_16.py`** — Capstone 16-bit x86 recursive-descent tracer (`functions`, `INT` calls, `IN`/`OUT` ports, call graph).
- **`flow.py`** — whole-program x86-16 stack, value/bitmask, and liveness analyzer.
- See `tools/pc98/recomp/README.md` for usage.

## PC-98 Emulator Reference (`vendor/pc98hle_emu/`)

Git submodule (`https://github.com/gameblabla/pc98hle_emu`) for running the original
PC-98 game headless, capturing reference frames, and recording OPN/OPNA audio.
