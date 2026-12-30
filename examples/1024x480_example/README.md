# PC-FX 1024-clock / 480i mixed-layer test (source + binaries)

A 1024x480 mixed-layer still for the PC-FX: V810 source, image encoder, the original
photograph and a reference screenshot.

## Run it

`disc/` holds a prebuilt CUE and its BIN files (not in git; `make cd` below builds the
same set in `source/tetsu-hires-480i/build/`). Keep them together, and use the toolkit's
own emulator with your **own PC-FX BIOS**:

    ./scripts/run-headless.sh --pcfx --frames 1800 --screenshot build/1024.png \
        examples/1024x480_example/disc/tetsu_hires_480i.cue

The even field (`tetsu_get_field()` = 0) carries rows 0, 2, 4.. and the odd field rows
1, 3, 5.. (HuC6261 manual 2.6.2). A pcfxemu older than commit `9802a2d` puts the odd field
on top and shows every pair of lines swapped; so does this example built before
2026-12-28 in a current one.

## Build from source

The Makefile uses the toolkit's common rules (`scripts/pcfx-rules.mk`); set
`PCFX_TOOLKIT_ROOT` if this directory is moved out of `examples/1024x480_example/`:

    cd examples/1024x480_example/source/tetsu-hires-480i
    python3 -m pip install pillow numpy scipy
    make clean && make cd
    python3 tools/verify_assets.py build

`source/tetsu-hires-480i/README_original.md` documents the original project,
including some historic test-status notes now superseded by the later v15 tests.

## What the example demonstrates

- 480 different interlaced source rows using separate odd/even field data.
- KING 256-dot direct-color background + two combined 4bpp HuC6270 VDC
  planes acting as a 256-color foreground with transparency.
- HuC6261 composition on a 1024-master-clock horizontal timing grid in 7 MHz
  mode, with foreground and background edges on different dot-clock grids.
- Only legal colours (red, green and blue in 0..255): the encoder also corrects dot pairs that share
  U and V. `make cd ILLEGAL_COLORS=1` switches that off, for LCDs only.
- Joypad I toggles the VDC overlay; II toggles the experimental half-dot mode.

**1024 × 480 is the digital mixer output format, NOT 1024 independent
horizontal pixels per scanline.** S-Video/component analog bandwidth and
TETSU visibility/priority constraints limit real perceived resolution.
The included PNG is a digital emulator frame, not a real-console capture.

## Package notes

- `disc/`: prebuilt CUE/BIN disc (ignored by git).
- `source/`: original C program, assets, Python encoder, generated KRAM/VDC
  image data, ELF, linker map, and Makefile plumbing.
- `preview/`: 1024×480 emulator capture of the example.
- `SHA256SUMS`: SHA-256 of the files kept in git.
