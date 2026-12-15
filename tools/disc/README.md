# tools/disc — discs a pressing plant can take

`pcfx_master.py` lays out a disc image built by `pcfx-cdlink` for pressing, checks it, and
makes a DDP 2.00 fileset of it with openddp (MIT source under `tools/disc/openddp`). The rules come
from FE_game's disc builder (`pcfx/tools/mkdisc.py`, `docs/PCFX-PORT.md` "Finding the data,
and its copy" and "Mode 2 Form 2") and the DDP work in `~/Documents/DEV/DDP` (plant reports in
`CD.txt`, the openddp README).

```sh
make disc-check        # any scripts/pcfx-rules.mk project: what master would change
make master            # $(OUT)/master/NAME.cue: the pressing layout (raw MODE1/2352)
make ddp               # ... and $(OUT)/ddp: DDP 2.00 fileset, verified with `openddp -i -y`

python3 tools/disc/pcfx_master.py check  game.cue
python3 tools/disc/pcfx_master.py master game.cue OUTDIR [--name N] [--cooked] [--ddp DDPDIR]
```

## The rules

| # | Rule | Why | What `master` does |
|---|---|---|---|
| 1 | A data track behind a track of another mode starts with a 2 s pre-gap (INDEX 00, 150 empty sectors of its mode) | Yellow Book; a plant's premastering re-lays a disc that breaks it | checks; the **first** data track's gap must be linked in (`TRACK1_WAV`), it is never added afterwards |
| 2 | An audio track behind data starts with a 2 s pre-gap | Red Book; players find audio through the TOC | adds silence |
| 3 | The last data track before audio, or at the disc's end, ends with 150 **empty** sectors | A plant zeroed the last 150 sectors of a data track, assuming they were the post-gap (Dreamcast pressing, `CD.txt`) | counts empty sectors already there, appends the rest |
| 4 | Every track is at least 4 s (300 sectors) | Red/Yellow Book minimum | pads the track's end |
| 5 | No all-zero `CATALOG` | an all-zero UPC/EAN goes into the DDP as is | drops it |
| 6 | Mode 1 tracks as raw MODE1/2352 | as retail PC-FX discs; burners and emulators read either | encodes sync, header, EDC, P/Q (`--cooked`: keep 2048) |
| — | Mode 2 Form 1 | HOFA's premastering does not take CD-XA Form 1 (`CD.txt`) | warns |
| — | over 74 min | not every player reads that far (79:59:74 is the limit) | warns / errors |

`master` never moves a data sector of the first data track: everything it adds goes **after**
the data, or in front of audio tracks behind it (CD-DA is found by track number through the
TOC; `pcfx-cdlink`'s `cddaheader` names track numbers, not LBAs). The mastered cue is checked
again, and openddp is run with `--no-postgap` because the post-gap is already in the image.

## The program's side: find data through the TOC

No layout file can promise where a plant puts the sectors. Programs on a pressed disc must find
their data the way the BIOS finds the boot track: **the drive's TOC first** (READ TOC; the data
sits at the same offset into the first data track as it did in the build), the LBA the program
was linked with only as a fallback, then that LBA ± 150 / ± 300 sectors, each candidate
checked by a header. `examples/rainbow-movie/src/rainbow_disc.c` (`Disc_Locate`) is that
lookup in a reusable form; FE_game's `pfx_cd.c` adds a second copy of the archive in tracks of
its own and recovery after a disc swap.

`--relocate-test` puts a 4 s audio track and a 2 s gap in front of the data track of a
data-first disc, moving every data LBA by 450 sectors, as a plant's different layout would: a
program that passes on that image finds its data through the TOC. Test images only.

## Default mixed-mode layout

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

Rebuild host tools after updating with `./scripts/build-host-tools.sh`. The
warning is pre-rendered. To reproduce it from the toolkit root run

```sh
espeak-ng -s 145 -w tools/disc/warning.wav 'This is a P C F X game disc. Please stop playback before the data track.'
```

The linker pads short WAVs to four seconds before calculating addresses.
Following FE_game's single-track layout, `finish_cd.py` adds 150 guard sectors
and another 150 before music. Only the first music track has an embedded
two-second pre-gap. Raw encoding starts at the physical LBA of INDEX 00.
`SECTOR_SIZE=2048` also selects cooked output. Pressing masters use raw sectors.

## openddp

`--ddp` uses the bundled tool built in `toolchain/bin` or an explicit override. It writes `DDPID`, `DDPMS`, `PQDESCR`,
`IMAGE*.DAT`, `IMAGE.CUE` and `CHECKSUM.MD5`; Mode 1 is stored as 2048-byte user data (CDM 10,
SSM 0, as Sonoris DDP Creator writes). Before a production run, ask the plant for a test
pressing: an emulator boot of the `.cue` and a verified DDP are not proof that a plant's
premastering keeps every sector.

## Verified (2026-12-15)

`examples/rainbow-movie`: the plain disc, the mastered disc (raw MODE1/2352, post-gap), the
`TRACK1_WAV` disc mastered and turned into a DDP (`openddp -i -y`: every checksum OK), and the
`--relocate-test` image all boot in pcfx-headless and play the movie with 0 held fields; the
relocated image finds it through the TOC at LBA 463 (linked 13). Not pressed.
