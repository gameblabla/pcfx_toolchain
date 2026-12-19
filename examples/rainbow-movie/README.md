# rainbow-movie — RAINBOW 480i RMV2 FMV with KING ADPCM stereo

Drop a video into `input/`, run `make`, get a bootable PC-FX disc that plays it:

```sh
cp ~/Videos/intro.mkv input/            # or any mp4/mkv/mov/webm; none: a test clip is generated
make                                    # encode, build, link: build/rainbow_movie.cue
make validate                           # headless emulator gate (counters, sound, screenshot)
make run                                # emulator screenshot after FRAMES fields
```

This player (`src/rainbow_player.[ch]`, `src/rainbow_disc.[ch]`) is reused directly from
**Time Gal PC-FX**. It replaces the earlier RMV1 3-bank player.

## What is on the disc

| | |
|---|---|
| Picture | 256×448 interlaced (14 RAINBOW 16-line strips per field, 8 black lines above and below in 480i), 29.97 Hz field pairs with adaptive holds |
| Format | **RMV2** (four 16-bit field offsets per 4-field timing slot); header + per-group checksums baked into RAM (`build/movie_header.h`) |
| Disc track | **Track 3**, raw 2352-byte **MODE2/2352 XA Form 2** (2324 B payload, EDC) by default; `MOVIE_MODE=1` uses MODE1/2352 (2048 B payload, EDC + P/Q parity) |
| Redundancy | `MOVIE_COPIES=2` writes the movie track twice back-to-back (`f2track.py`); media errors switch reads to the other copy |
| Sound | KING ADPCM rate code 0 (31468.5 Hz = 525 samples/field), voice 0 left, voice 1 right, beam-search encoder with `--land` (ends at `(0, 0)`) |
| Encoder | `tools/rainbow/rainbow_movie.py` + `field.c` (DC/AC trellis, NULL runs, block-edge refinement, coherent odd-field error) |
| Rate budget | `SECTORS=9` (Form 2) / `SECTORS=10.25` (Mode 1), `DRIVE_RATE=142` sectors/s |

Make variables: `INPUT=`, `MOVIE_MODE=2` (`1` for Mode 1), `SECTORS=9`, `DRIVE_RATE=142`,
`MOVIE_COPIES=2`, `FIT=contain` (`stretch`, `crop`), `GAIN_DB=0`, `AUDIO=0`, `MAX_SECONDS=`,
`FRAMES=`. Paths may not contain spaces (Make): rename or symlink.

## Using the player in your program

1. Copy `src/rainbow_player.[ch]` and `src/rainbow_disc.[ch]` into your `src/`.
2. Encode your video with `tools/rainbow/rainbow_movie.py --header build/movie_header.h --cold`.
3. Append the `.rmv` as track 3 with `CD_FINISH = PYTHONPATH=$(ROOT)/tools/disc $(PYTHON) $(ROOT)/tools/rainbow/f2track.py $(abspath $(DISC_CUE)) $(abspath build/movie.rmv)`.
4. Include `movie_header.h` and `rainbow_player.h`, implement the four callbacks (`Game_Field`, `Game_Buffering`, `Game_Switch`, `Game_Idle`), and call:

```c
Rainbow_Init(LINKED_TRACK_LBA);                      /* BINARY_LBA_<NAME>_PROGRAM_BIN - 2u */
Rainbow_SetCopy(MOVIE_COPY_SECTORS);                 /* 0 if MOVIE_COPIES=1 */
uint32_t lba = Rainbow_Locate(0u, MOVIE_SECTOR_BYTES); /* TOC lookup for track 3 */
if (Rainbow_Play(g_movie_header, lba, 1) == RAINBOW_OK) {
    while (Rainbow_Service() != 0) {
        /* pump chunks into KRAM + RAM read-ahead */
    }
}
Rainbow_Stop(1);
```

See `src/main.c` for a complete, minimal example (with RUN-to-skip).
For seamless movie-to-movie chaining, call `Rainbow_Queue(next_header, next_lba)` while the
current movie plays (and omit `--cold` when encoding queued movies).

## Memory and hardware resources

| Resource | Use |
|---|---|
| KRAM page 0 words `0x00000–0x3FFFF` | ring read-ahead buffer (lower 256K words) |
| KRAM page 1 words `0x00000–0x2AF5F` | ring read-ahead buffer (total: 376 Form 2 sectors) |
| KRAM page 1 words `0x2AF60–0x2F7FF` | two 8-sector DMA staging buffers for reads into RAM |
| KRAM page 1 words `0x2F800–0x2FFFF` | scratch sector (locate / keep-alive) |
| KRAM page 1 words `0x30000–0x3FFFF` | ADPCM rings: left `0x30000`, right `0x38000` (32K words each) |
| Main RAM | 648 Form 2 sectors (~1.51 MB) read-ahead buffer — **program `__end` must stay below `0x1F0000`** |
| Interrupt level 13 | KING raster interrupt at line 2: re-arms RAINBOW 14-strip transfer, manages audio & underrun recovery |

`g_rainbow_stats` (`rainbow_player.h`) holds all 21 runtime counters read by `make validate`.

## Verification

- `make validate` runs `tools/rainbow/validate_movie.py` in `pcfx-headless`: checks `found_by=toc`,
  all pictures shown, `held_fields == 0`, `late_sound_chunks == 0`, `failed_reads == 0`,
  `lost_chunks == 0`, stereo audio RMS, and mid-movie screenshot MAE against the host decode.
- `make check-map` verifies `__end < 0x1F0000` so the RAM read-ahead never overlaps the BIOS
  work area.
- **Note**: emulator passes verify what `pcfxemu` implements; always confirm on real hardware
  for release claims.
