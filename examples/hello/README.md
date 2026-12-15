# Hello / bring-up

This is the copied `pcfx-bringup` template with paths made relative to this
repository. It clears and double-buffers a KING BG0 256x240 bitmap, writes a YUV
palette, reads the pad, and waits on the Tetsu raster.

```sh
../../scripts/build-host-tools.sh
make cd
```

Use `scripts/pcfx-rules.mk` and run `make cd`. Track 1 is the bundled generic
eSpeak NG warning. Track 2 contains the boot program and all `APPEND` files in
one MODE1/2352 track. Music starts on track 3, with two short demo WAVs by default.
Keep the CUE and **every** referenced BIN together.

```sh
make cd MODE1=1                     # MODE1/2048 fallback for CD-R testing
make cd TRACK1_WAV=my-warning.wav   # replace the warning
make cd CDDA_DIR=music              # replace demo tracks with sorted WAVs
make cd CDDA_DIR=                   # omit music
make disc-check
```

Set `APPEND` before including the rules. Keep only the startup program in the BIOS
load. The generated `build/lbas.h` counts the actual warning and the embedded
150-sector pre-gap. The rules relink until addresses settle. Both formats carry
2048 user bytes per sector and use identical logical addresses. Never hard-code
the first data LBA. Use the TOC and the linked offset for relocated discs.

The resulting `game.cue` needs an external BIOS to run under `pcfx-headless`:

```sh
PCFX_BIOS_DIR=/path/to/bios ../../scripts/run-headless.sh \
  --pcfx --frames 1800 --screenshot game.png game.cue
```

Read `PCFX_Skills/pcfx-bringup/SKILL.md` before modifying the initialization sequence.
