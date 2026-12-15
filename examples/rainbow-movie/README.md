# rainbow-movie — RAINBOW FMV with KING ADPCM stereo, 256×480i, 8 sectors a picture

Drop a video into `input/`, run `make`, get a bootable PC-FX disc that plays it:

```sh
cp ~/Videos/intro.mkv input/            # or any mp4/mkv/mov/webm; none: a test clip is generated
make                                    # encode, build, link: build/rainbow_movie.cue
make validate                           # headless emulator gate (counters, sound, screenshot)
make run                                # emulator screenshot after FRAMES fields
make ddp                                # pressing layout + DDP 2.00 fileset (tools/disc/README.md)
```

The player is the XenoSaga PC-FX port's `movie` program (2026-12-10), rewritten as a
readable library (`src/rainbow_player.c`, `src/rainbow_disc.c`) with a one-call API and
a TOC-first disc lookup taken from FE_game.

## What is on the disc

| | |
|---|---|
| Picture | 256×480 interlaced, 14.985 pictures a second (4 fields each); each picture is two RAINBOW frames, its even and its odd rows |
| Video rate | 8 sectors a picture on average (`SECTORS=`), per-chunk rate control over the 16 RAINBOW scales |
| Sound | KING ADPCM, rate code 0 (31468.5 Hz = 525 samples a field), voice 0 left, voice 1 right |
| Stream | ~126 sectors a second: chunks of ≤128 sectors (14 pictures at 8 sectors), one READ(10) each |
| Fit | `FIT=contain` (default) letterboxes into the 4:3 frame; `stretch` fills; `crop` cuts the sides |

Make variables: `INPUT=` (default: first video in `input/`, else the test clip),
`SECTORS=8`, `FIT=contain`, `RATE=0` (1 = half-rate sound), `GAIN_DB=0`, `AUDIO=0` (no sound),
`MAX_SECONDS=` (encode only the start), `TRACK1_WAV=warning.wav` (replace the default eSpeak track), `MODE1=1` (2048 fallback),
`FRAMES=` (for `make run`). Paths may not contain spaces (Make): rename or symlink.

Encoding runs one chunk per core: the 12-second test clip (13 chunks) takes ~20 s on 16
cores, and longer movies scale with their chunk count over the core count. The output is
deterministic, and it is redone only when the input or a setting changes. `build/movie_preview.png` shows five host-decoded
pictures; `build/movie.json` lists every chunk's scale, softening and size.

## Using the player in your program

Copy `src/rainbow_player.[ch]` and `src/rainbow_disc.[ch]`. Append the `.rmv` to the disc
(`APPEND := build/movie.rmv` in a `scripts/pcfx-rules.mk` Makefile) and:

```c
#include "lbas.h"                 /* written by pcfx-cdlink */
#include "rainbow_player.h"

Rainbow_Init(BINARY_LBA_MYGAME_PROGRAM_BIN - 2u);   /* the data track's first sector as linked */
Play_Video(BINARY_LBA_INTRO_RMV);                   /* blocks; RUN skips; RAINBOW_OK / _SKIPPED / error */
```

Low level, for a program with its own loop:

```c
if (Rainbow_Open(lba) == RAINBOW_OK && Rainbow_Start() == RAINBOW_OK)
{
    while (Rainbow_Service())     /* reads the next chunk when its bank is free (~1 s, blocking) */
    {
        if (want_to_stop)
        {
            break;
        }
    }
}
Rainbow_Stop();
```

`Rainbow_FieldCount()` / `Rainbow_WaitFields(n)` give the field clock the player's raster
interrupt keeps. `g_rainbow_stats` (`rainbow_player.h`) holds the counters the emulator gate reads.

### Finding the movie: TOC first, linked LBA as the fallback

The LBA you pass is the one the program was **linked** with. `Disc_Locate` (as FE_game's
`pfx_cd.c`) asks the drive for its TOC (READ TOC, MSF, all tracks in one reply, the whole
list validated), and reads the movie at *first data track + (linked LBA − linked data
track)*. Only if that fails does it try the linked LBA itself, then the linked LBA ± 150 and
± 300 sectors (a 2-second gap more or less). Each candidate must start with the `RMV1`
header. `g_rainbow_stats.found_by` records which route worked (1 TOC, 2 linked, 3 searched).

Why: a pressing plant may lay the disc out differently from the `.cue` (a gap added or
dropped moves every sector behind it). Tested here by `pcfx_master.py --relocate-test`, which
moves the data track 450 sectors after linking: the movie is found through the TOC at LBA 463
(linked: 13) and plays with 0 held fields. Built with `EXTRA=-DRAINBOW_TEST_NO_TOC`, the same
disc fails to find it — that is the case the TOC lookup covers.

## Resources the player takes while a movie plays

| Resource | Use |
|---|---|
| KRAM page 0 words 0x00000–0x3FFFF | chunk banks 0 and 1 |
| KRAM page 1 words 0x00000–0x1FFFF | chunk bank 2 (also the header/locate scratch before playback) |
| KRAM page 1 words 0x20000–0x2FFFF | ADPCM rings, left 0x20000, right 0x28000 (32K words each, 4.2 s) |
| KRAM page 1 words 0x30000–0x303FF | keep-alive read target |
| KING register 0x0F | SCSI nibble per read, RAINBOW nibble per field; ADPCM page 1 |
| Interrupt level 13 | KING raster interrupt at line 2: re-arms the RAINBOW each field, starts the voices |
| RAM | 64 KB header buffer (`RB_HEADER_MAX_SECTORS`, ~13 minutes of movie) |

`Rainbow_Init` clears all of KRAM and switches the KING BGs off; set your own display up
again after the movie.

## Measured (pcfx-headless, toolkit emulator, 2026-12-15)

| Clip | Pictures | Sectors/s | Held fields | Late sound | Failed reads | Longest read | Least lead |
|---|---|---|---|---|---|---|---|
| test clip, 8 sectors | 180 | 125.7 | 0 | 0 | 0 | 48 fields | 66 fields |
| same, relocated data track (TOC) | 180 | 125.7 | 0 | 0 | 0 | 48 | 66 |
| same, audio track 1 + mastered raw MODE1/2352 | 180 | 125.7 | 0 | 0 | 0 | 48 | 66 |
| real 16:9 recording (4.3 s) | 65 | 127.7 | 0 | 0 | 0 | 51 | 65 |
| test clip, **12** sectors (over the drive's rate) | 180 | 181.3 | **420** | **13** | 0 | 45 | 0 |

The last row is the gate failing on purpose: past ~138 sectors a second (the 2x drive with each
READ's latency) pictures are held and sound arrives late. 8 sectors a picture is the last rate
that streams, with one chunk of margin (lead ≈ one chunk's 56 fields of playout); **7 is the
fallback if a console holds pictures at 8** (XenoSaga docs/PCFX-PORT.md).

## What is not verified

- **Nothing here has run on a console.** pcfx-headless implements what pcfxemu implements; a
  clean run is not proof for retail hardware (AGENTS.md). The SCSI byte routines and the
  count-0 DMA shape have console records in FE_game/XenoSaga and libgamefx; the movie player as
  a whole does not.
- The KING-pair rule (every select/data pair with interrupts off; the interrupt restores the
  select) follows the console finding behind the skill's warning; the emulator performs KING
  accesses atomically and cannot show a violation.
- Strip size is capped at 2 KB by the encoder (FE_game's console test page 9 decoded a 5 KB
  strip in time); heavier K-bus load (a KING BG over the movie) is unmeasured.
