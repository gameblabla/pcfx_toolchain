# CD-DA player on libgamefx

The disc's music tracks through `eris/cdda.h`. All of it is in `src/main.c`: `eris_cdda_music_init`, `_play`, `_pump_fields` once a frame, and
`eris_cdda_before_read` / `eris_cdda_notify_cd_read` round a data read.

```sh
make cd                          # two demo tracks from tools/disc/music
make cd CDDA_DIR=/path/to/wavs   # your own, one track per WAV, sorted by name
make run
```

Left/right: track. Up/down: volume. I: pause and resume. II: a data read, after which the music goes on from where it was.

It needs the libgamefx whose `eris/cdda.h` has `eris_cdda_music_pump_fields` (2026-12-28). What goes over the bus, and what was tested:
`../cdda-lowlevel/README.md`; the rules: `PCFX_Skills/pcfx-audio` §2. The library's version passed the same runs in `pcfx-headless`; it has not run on a console.
