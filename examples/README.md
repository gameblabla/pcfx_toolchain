# Examples

- `vdc-animated-16color/` — move and animate the supplied 24×34 Yuri sprite strip as
  16-colour VDC hardware sprites on black.
- `vdc-animated-256color/` — minimal Doom-style paired-VDC 256-colour sprite animation.
- `vdc-scroll-map/` — VDC BXR ring scrolling of the `map_test/` side-scrolling map;
  autoplay pauses for manual movement and RUN resumes it.
- `king-still-modes/` — CD-loaded KING BG0 stills in 4bpp, 8bpp, 64K Y8U4V4 hicolor,
  or 16M YUV422 (`make MODE=... run`; all four render in the headless emulator).
- `image-cd-viewer/` — the supplied 3840×2160 image, fitted with letterboxing,
  encoded as a RAINBOW still, and loaded from an appended CD asset.
- `adpcm-sample-game/` — CD-loaded one-shot KING ADPCM coin pickup.
- `adpcm-stream-game/` — CD-streamed KING ADPCM tune with alternating half-buffer refills.
- `cdda-libgamefx/` — CD-DA music with the library's `eris_cdda_music_*`: tracks, volume, pause, and a data read
  the music survives. Start here.
- `cdda-lowlevel/` — the same player on its own driver, `cd_music.c`: every drive command in view (D8 seek and pause,
  D9 play, DD check), never waiting for the drive.
- `psg-game/` — controller-driven SoundBox PSG melody, waveform and noise demo.
- `bios-save-game/` — star-catching mini-game with BIOS `/SRAM` score save/load.
- `game-demo-common/` — shared 8bpp HUD and frame-wait helpers for the small game demos.
- `hello/` — standard PC-FX CD bring-up using the verified KING BG0 bitmap template.
- `pc98-port-template/` — 7 MHz 480i KING + dual-VDC starter for PC-98 ports
  (`scripts/new-project.sh --template pc98-480i NAME DEST`); helpers in `pc98-common/`.
- `palette-fade/` — a static indexed KING picture faded by 16 blanking-safe palette
  writes per field; measured at 60 updates per second in the headless emulator.
- `hello-huexe/` — the same program converted to `HuEXE001` for the PC-FXGA loader.
- `large-cd-assets/` — a boot image plus a generated 384 KiB external CD asset,
  linked with the streamed large-game `pcfx-cdlink` path.
- `rainbow-still/` — a RAINBOW (HuC6271) still image from any 256x240 PNG, DMA'd
  from CD into KRAM, re-armed per field, with endless horizontal pan; `make validate`
  gates it in the emulator. For RAINBOW video see `rainbow-movie/` (or the older PCFV + MP2
  player in `../vendor/pcfx_rainbow_mp2_adpcm/`).
- `rainbow-movie/` — any mp4/mkv dropped into `input/` played as 256×480i RAINBOW video at
  8 sectors a picture with KING ADPCM stereo sound; `Play_Video(lba)` with a TOC-first disc
  lookup; `make validate` gates it in the emulator, `make ddp` makes a pressing fileset.
- `../vendor/libpcfx/examples/` — the SDK's controller, VDC, sound, SCSI, KING,
  backup-memory, and interrupt examples. They are the hardware API ground truth.
- `../PCFX_Skills/pcfx-3d-pipeline/template/` — a verified software-3D cube template
  and host-side test harness.

Every example Makefile sets a few variables and includes `scripts/pcfx-rules.mk`, the
common build rules (compile, link, disc with LBA relinking, HuEXE, `run`, `clean`, and
`master` / `ddp` / `disc-check` for pressing: `../tools/disc/README.md`); the
rules include `scripts/pcfx-toolchain.mk` (V810 LLVM clang + ld.lld). They link with
the instruction-cache layout in `icache.ld` when a project has one, and `make icache`
trains it from emulator traces (`../tools/icache/README.md`). The toolchain files
are `toolchain/v810-llvm`, `toolchain/v810-sysroot` and `vendor/libgamefx`; export
`V810_LLVM`, `V810_SYSROOT` or `LIBGAMEFX` to point them elsewhere. Build products are disposable and
are ignored by Git.
