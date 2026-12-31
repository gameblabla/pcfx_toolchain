# CD-DA player, low level

Plays the disc's music tracks with a driver of its own. (`../cdda-libgamefx` is the same program on the library.) `src/cd_music.c` and `src/cd_music.h` are the part to copy into a project;
`src/main.c` shows how little a game has to do with them.

```sh
make cd                          # two demo tracks from tools/disc/music
make cd CDDA_DIR=/path/to/wavs   # your own, one track per WAV, sorted by name
make run
```

Left/right: track. Up/down: volume. I: pause and resume. II: a data read, after which the music goes on from where
it was. The square moves every field, also while the drive seeks.

## The method

| Step | Command |
|---|---|
| once, at boot | TEST UNIT READY until good, `DB` SET STOP-TIME 0, `DE` READ TOC |
| a track is wanted | `D8` with PLAY = 0: seek to its first sector (M:S:F from the TOC) and stay paused |
| the `D8` has **answered** | `D9` to 2 sectors before the next track; mode 4 = the drive loops it, 3 = once |
| the `D9` is refused | the same `D9` again 8 fields later, no new `D8` |
| it plays | `DD` after 8 fields: is it the wanted track? Then one every 600 fields |
| a data read | mute, take the answer in flight, read; 8 fields after its end `D8` to where the music was, `D9` |

One pump per frame goes on with one command: its bytes in steps as the drive takes them, its answer a piece at a time. It never waits. Why each rule is there: `PCFX_Skills/pcfx-audio` §2.

## What is tested

- The method: the music of Rusty, Z-Fighter and FE_game, on a real console (reported by their author).
- This file: `pcfx-headless` only, 2026-12-28. A disc with one tone per track showed which track sounds: start, change, three changes
  within 20 fields, pause, read, play once, no TOC, five refused `D9`s, CD-R seek times, and a drive that hangs in its first `D8`,
  `D9` or `DD` (the music came back each time; a hang is given up after 20 s in a seek, 3 s in a `DD`).
- 2026-12-31, hand-over in steps: the longest pump call went from 229 to 5 display lines (10 in the run with a hung `DD`); track changes, pause, reads and the
  hangs above (also `DE` and `READ(10)`) gave the same results as before. Not on a console.
- No field was missed on a pressed disc's timing apart from the read itself. With `PCFXEMU_CD_MEDIA=cdr` a command or a
  `DD` cost 1 or 2 fields.

To repeat a fault: `PCFX_CD_HANG=d9:1 PCFXEMU_CD_TRACE=1 make run FRAMES=3600`.
Watch `g_cd_music` (state, commands sent, confirmed, refused, resets) with `--ram-word`; `g_fields` shows missed fields.
