---
name: pcfx-cd-assets
description: Getting data onto and off a PC-FX disc - the APPEND/lbas.h LBA mechanism, CD to RAM and CD to KRAM reads, DMA vs PIO, when CD access is safe, RAM budgeting in 2 MB, asset build pipelines, finding data through the drive's TOC before the linked LBA, and laying a disc out for pressing (Red/Yellow Book gaps, audio track 1, DDP via make master / make ddp). Use when adding assets, loading levels or graphics at runtime, when a load hangs or returns garbage, when the program no longer fits in RAM, or when a disc is going to a pressing plant.
---

# Assets and the CD

## 1. How data gets on the disc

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

## 2. Reading at runtime

libpcfx (`pcfx/cd.h`) provides both destinations:

- **CD → main RAM** — for level data, code overlays, anything the CPU parses.
- **CD → KRAM** — for graphics, straight into the framebuffer/BG memory without a bounce
  through RAM. `eris_cd_read_kram_retail()` is the documented shape that retail discs use.

Prefer the library calls. The CD path is the single most hardware-sensitive area on this
machine, and libpcfx's implementation is the product of a long real-hardware debugging
campaign:

- DMA vs PIO, and count-0 (phase-driven) vs count-bounded arming, behave differently on
  silicon than in emulation. libpcfx's history contains several revert commits here.
- **Verify every DMA destination** rather than trusting SCSI status
  (`cd: verify every DMA destination instead of trusting SCSI status`) — the drive can
  report success having written nothing. libpcfx now gives *every sector* its own verify probe.
- **Full SCSI bus reset (not SEEK) between read retries.**
- **Disarm KING SCSI DMA (register `0x0B`) at every teardown.**
- **Pause the interval timer across every CD operation** — a timer IRQ inside a CD/KING
  sequence corrupts it.

`vendor/libpcfx/docs/CD_DMA_MATRIX_RESULTS.md` records an actual hardware test matrix; read it
before changing a CD path, and `vendor/pcfxemu/docs/king-dma-erratum.md` /
`king-pio-read-erratum.md` for where the emulator deliberately models hardware faults.

## 3. When CD access is safe

**The CD is a live writer into KRAM and a source of IRQs.** Reading during gameplay can
corrupt graphics and cost unpredictable frame time.

The pattern that worked: **load at defined points** (level start, screen transitions) and
**keep the CD idle during gameplay**. If you
must stream, route CD-DMA to a KRAM page your renderer is not using ([pcfx-kram-layout]),
and gate the transfer to vertical blanking.

Also: you cannot stream data and play a CD-DA track at the same time — one drive.

- **Check that no stage reads the disc while CD-DA plays:** audit every stage script and
  transition path. Reading data during an active CD-DA track stops/rewinds the music;
  either preload during silent transitions/fades or switch that scene to ADPCM streaming.

### Eliminating transition pauses (packing, co-location, read-ahead)

On a 2× CD-ROM drive (150 sectors/s), loading transitions can often be cut in half
without changing compression:

- **Pack files end-to-end inside one container blob** instead of aligning every small
  file to its own 2048-byte CD sector. Eliminates sector slack and per-file seek overhead.
- **Co-locate cutscene/dialogue art next to the stage chunk that uses it** (even if a
  shared picture is duplicated once on disc) so transitions perform one contiguous read
  instead of seeking back and forth across the disc.
- **Read ahead and overlap decompression:** prefetch the next stage chunk (including its
  transition art) while the player is finishing the current segment, and decompress the
  next area while dialogue text or a fade is on screen.
- **End fixed-length transition fades early** as soon as the next chunk is ready, rather
  than always sleeping through a worst-case black screen inherited from a slower platform.

## 4. The 2 MB RAM budget

Code, data, heap and stack share **2 MB**. `pcfx-cdlink` prints your position:

```
Code+data Size: 4096
Stack+heap Free Space: 2058240
```

Watch that number. Techniques used here when it got tight:

- **`-Os` for cold code**, `-O2`/`Ofast` islands only for hot loops.
- **`-ffunction-sections -fdata-sections` + `--gc-sections`** so unused library entry
  points are dropped (libpcfx builds this way).
- **No float, no 64-bit math** — each drags ~1 KB of libgcc helpers in
  ([pcfx-v810-performance]).
- **Overlays**: when the resident program cannot fit in RAM, partition it into a resident
  core plus explicitly paged overlay arenas, routing cross-overlay calls through
  veneers. This is a large architectural commitment; use it only when simpler asset
  streaming and code-size reductions are insufficient.
- **Keep assets on the disc and page them in** rather than baking everything into the image.
- Add a **build-time memory budget report and gate** so an overrun fails the build instead
  of failing to boot. See [pcfx-freestanding-runtime] for the final map and ELF audit.

## 5. Asset pipelines

Convert art offline, in Python, into headers or raw files. Rules learned here:

- **Bake the KING pixel-pair byte order at build time** (`swap_pixel_pairs`), never per
  frame — see [pcfx-king-framebuffer].
- **Bake palettes as YUV**, using the same converter the runtime would
  ([pcfx-yuv-palette]). If a Python tool and the C runtime both convert, they must be
  bit-identical or colours drift.
- **Remap index 0** if the art uses it as a real colour — it is transparent.
- Keep the generated headers **in the repo** and regenerate deterministically, so a build
  is reproducible and diffs are reviewable.
- Checksum the outputs (several projects here keep `SHA256SUMS`) so you can tell whether
  an asset actually changed.

### Cutscene streaming startup latency

On the PC-FX 2× CD-ROM drive (150 sectors/s), synchronously pre-decoding a full 17–64
frame lookahead ring before starting audio/motion adds 3–6 seconds of dead freeze on
frame 0. For story/NPC cutscenes:

- Keep the full ring capacity for live playback, but cap synchronous startup prefill to
  **3–4 frames** before starting audio and motion.
- Preserve the already-prefetched CD sector window across directory validation instead of
  clearing `cd_window_count` and forcing a redundant re-read of sectors `0..N`.
- When uploading a 256-colour room backplate to KING KRAM before frame 0, decode one
  8-pixel tile row at a time rather than calling a per-pixel bitplane helper 82,560 times
  at `-Os`, and keep `out.h` (not `out.w`, which splits on the 16-bit bus).

### Smooth dual-stream FMV + ADPCM CD-ROM streaming

When streaming compressed video packets to RAM alongside KRAM ADPCM audio:

- Use `libgamefx`'s retail Hudson SDK driver **`eris_cd_read_hudson()`** with two ping-pong
  KRAM scratch halves (e.g. `8192` words = two 8 KiB halves) instead of `eris_cd_read_dma()`
  (which issues a separate `READ(10)` per chunk and copies KRAM→RAM synchronously) or CPU-PIO
  `eris_cd_read()`. Keep a fallback to `eris_cd_read_dma()`/`eris_cd_read()` for safety.
- **Avoid 4-seek-per-audio-half thrashing:** do not insert a multi-field sleep between the
  four 16 KiB chunks of a 64 KiB ADPCM half-ring refill if the main loop can interleave a
  video seek in between. Whenever the video lookahead ring has `>= 2` buffered frames,
  stream the remaining contiguous 16 KiB audio chunks back-to-back (1 CD seek per 64 KiB
  half instead of 4).
- **Adaptive video readahead bursts:** size CD readahead bursts to the lookahead ring fill
  (e.g. `16` sectors when `< 4` frames buffered, `32` when `< 8`, full `63`-sector burst
  once `>= 8`) so low-ring/startup frames refill promptly without blocking for 126 KiB.

## 6. Large animation archives: append after the boot image

Do not use ordinary `bincat` asset concatenation when a large archive would become part of
the BIOS-loaded executable image. A 1.7 MiB animation archive can consume nearly all 2 MiB
main RAM before the program starts.

Use this layout instead:

```text
pcfx-cdlink base image: boot program only
asset start LBA:        base image sector count
final disc:             base image followed by sector-padded archive
runtime header:         generated asset LBA
```

If the generated LBA changes after recompilation, rebuild the program and package again.
The final packager must verify sector alignment and that the generated header matches the
actual appended location.

For the character animation viewer, the verified base image is 300 sectors and the PCA1
archive begins at LBA 300. The BIOS loads 237,568 bytes rather than the 1.72 MiB archive.

### Page-qualified KRAM DMA bounce addresses

When `eris_cd_read_dma` uses a KRAM page-1 scratch window, include bit 31 in the scratch
word address:

```c
#define KRAM_PHYS_PAGE1 0x80000000u

int ok = eris_cd_read_dma(lba, ram_dst, byte_count,
                          KRAM_PHYS_PAGE1 | scratch_word,
                          scratch_words);
```

Without `KRAM_PHYS_PAGE1`, the DMA engine can write page 1 while the SDK verification
probe reads page 0. The read then appears to fail and retry forever even though the data
reached KRAM. Route SCSI, RAINBOW and ADPCM pages deliberately, restore the normal page
setting after the transfer, and choose a bounce range that cannot overlap a live display,
ADPCM, RAINBOW or renderer allocation.

For the complete shared-rig animation pipeline, read `pcfx-character-animation`.

## 7. Finding data on a pressed disc: the drive's TOC first

`lbas.h` holds the LBAs **of the image you built**. A pressing plant's premastering may
lay the disc out differently (a 2 s gap added or dropped moves every sector behind it;
CD-R burners differ too). Programs on a disc meant for pressing find their data the way
the BIOS finds the boot track:

1. **READ TOC** (0x43, MSF, start track 0, allocation 0x324: the drive builds the whole
   list including the lead-out AA and cuts it to the allocation, so ask once with room for
   99 tracks). Validate the *whole* list before using any of it (track numbers in order,
   MSF ascending, ≥ 150, AA last) — FE_game `pfx_cd.c` `toc_attempt`. Control bit 2 marks a
   data track; its INDEX 01 LBA = MSF − 150.
2. Data = **first data track + (linked LBA − linked data-track LBA)**. The linked data
   track is the boot program's `BINARY_LBA_…_PROGRAM_BIN − 2` (pcfx-cdlink puts two boot
   sectors in front of it, and counts an audio track 1 and its pre-gap when present).
3. Only if that fails: the linked LBA, then ± 150 and ± 300 sectors.
4. Check every candidate by a header/magic in its first sector; never trust a guessed LBA.

Reusable code: `examples/rainbow-movie/src/rainbow_disc.c` (reused from Time Gal PC-FX:
`Disc_DataTracks`, `Disc_Locate`, `Disc_SetBlock` for 2324 B Form 2 or 2048 B Mode 1,
`Disc_ReadToKram`, `Disc_ReadVerified`, `Disc_ReadLaidOut`, `Disc_ReadToRam`,
`Disc_SetPatience`, `Disc_MediaFault`, `Disc_SetIdle`). Combined with `tools/rainbow/f2track.py`
(`MOVIE_COPIES=2` by default) and `tools/rainbow/checks.py`, it detects damaged Form 2 sectors
via per-8-sector-group checksums, repairs them, or switches to the second copy. CPU PIO reads
of leftover data stop the sound timer to avoid the console bus-poisoning erratum
(`pcfxemu docs/king-pio-read-erratum.md`).

Tested (pcfx-headless, 2026-12-15): a disc whose data track was moved 450 sectors **after**
linking (`pcfx_master.py --relocate-test`) is found through the TOC and plays; the same
program built without the TOC step (`-DRAINBOW_TEST_NO_TOC`) does not find its data.

**SCSI during display-critical work.** libgamefx's `eris_scsi_*` / `eris_cd_read*` run a
whole command or answer with interrupts off. If a line or field interrupt must stay on time
while the drive works (a movie, a raster effect), send commands and read answers a byte at a
time with only each byte's KING pair interrupt-atomic (`rainbow_disc.c` `drive_command` /
`drive_byte_in`, from XenoSaga/FE_game `hand_over` / `byte_in`; console finding
2026-12-07: the library's long interrupts-off stretches showed as a black band).

## 8. Discs for pressing: `make master`, `make ddp`

Every `scripts/pcfx-rules.mk` project has:

```sh
make disc-check                      # report the layout and what master would change
make master                          # $(OUT)/master/NAME.cue: pressing layout
make ddp                             # + DDP 2.00 fileset via openddp, verified (-i -y)
make TRACK1_WAV=warning.wav ...      # override the default eSpeak warning
make CDDA_DIR=music ...              # CD-DA tracks after the data
```

`tools/disc/pcfx_master.py` (rules from FE_game's `mkdisc.py` and the DDP notes; full table
in `tools/disc/README.md`):

- a data track behind another mode starts with a **2 s pre-gap** — for the first data track it
  must be *linked in* (`TRACK1_WAV`), never added afterwards (that would move linked LBAs);
- an audio track behind data gets its 2 s pre-gap;
- the last data track ends with **150 empty sectors** (a plant zeroed the last 150 sectors of a
  data track, taking them for the post-gap — Dreamcast pressing, `~/Documents/DEV/DDP/CD.txt`;
  never let real data sit there);
- every track ≥ 4 s; no all-zero CATALOG; Mode 1 written as raw MODE1/2352 (EDC + P/Q);
- warns on Mode 2 Form 1 (HOFA premastering does not take it) and on discs over 74 minutes.

It never moves the first data track's sectors; tracks behind the data move, and CD-DA is
found by track number (pcfx-cdlink's `cddaheader` names numbers, not LBAs). openddp runs with
`--no-postgap` because the post-gap is already in the image. A verified DDP and an emulator
boot are **not** proof that a plant keeps every sector: ask for a test pressing.

## Related

[pcfx-bringup] for the disc build · [pcfx-kram-layout] · [pcfx-audio] ·
[pcfx-emulator-testing] · [pcfx-character-animation] · [pcfx-freestanding-runtime].
