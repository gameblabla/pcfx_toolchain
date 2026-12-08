# PC-FX 1024-clock / 480i mixed-layer test (source + binaries)

This archive is **the standalone 1024×480 example**, not a new emulator release.
It includes the PC-FX V810 homebrew source, image encoder, original supplied
photograph, generated assets, bootable-format CUE/BIN image, V810 ELF and
program binary, plus Linux x86-64 PCFXemu v15 binaries for testing.

## Run the compiled example

Keep `disc/tetsu_hires_480i.cue` and `disc/tetsu_hires_480i.bin` together.
Point an existing PC-FX emulator/loader at the CUE file. For the included
headless build, use your **own PC-FX BIOS** (not included):

    emulator/linux-x86_64/pcfx-headless --help

Then invoke with the appropriate BIOS-directory and screenshot arguments
for your environment. `pcfx-sdl3-ui` was compiled against an offscreen SDL3
library and might need relinking or a desktop SDL3 install for normal windows.
The emulator executables are Linux x86-64 only; the PC-FX homebrew disc itself
is platform-independent.

## Build from source

The Makefile uses the toolkit's common rules (`scripts/pcfx-rules.mk`); set
`PCFX_TOOLKIT_ROOT` if this directory is moved out of `examples/1024x480_example/`:

    cd examples/1024x480_example/source/tetsu-hires-480i
    python3 -m pip install pillow numpy scipy
    make clean && make cd
    python3 tools/verify_assets.py build

The original toolkit supplies `vendor/libpcfx`, `toolchain/v810-gcc`, and
`toolchain/bin/pcfx-cdlink-large`. Those toolchain components are NOT bundled.

`source/tetsu-hires-480i/README_original.md` documents the original project,
including some historic test-status notes now superseded by the later v15 tests.

## What the example demonstrates

- 480 different interlaced source rows using separate odd/even field data.
- KING 256-dot direct-color background + two combined 4bpp HuC6270 VDC
  planes acting as a 256-color foreground with transparency.
- HuC6261 composition on a 1024-master-clock horizontal timing grid in 7 MHz
  mode, with foreground and background edges on different dot-clock grids.
- Joypad I toggles the VDC overlay; II toggles the experimental half-dot mode.

**1024 × 480 is the digital mixer output format, NOT 1024 independent
horizontal pixels per scanline.** S-Video/component analog bandwidth and
TETSU visibility/priority constraints limit real perceived resolution.
The included PNG is a digital emulator frame, not a real-console capture.

## Package notes

- `disc/`: complete CUE/BIN PC-FX CD, playable without recompiling.
- `source/`: original C program, assets, Python encoder, generated KRAM/VDC
  image data, ELF, linker map, and Makefile plumbing.
- `emulator/`: optional current v15 headless and SDL3 Linux binaries,
  PCFXemu license; no copyrighted BIOS.
- `preview/`: 1024×480 emulator capture of the example.
- `SHA256SUMS`: SHA-256 per included payload file.
