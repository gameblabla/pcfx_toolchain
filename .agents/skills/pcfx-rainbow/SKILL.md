---
name: pcfx-rainbow
description: PC-FX RAINBOW (HuC6271) video - start-from templates for stills and FMV, putting an mp4/mkv on a disc as 256x448/480i RMV2 RAINBOW video with beam-search KING ADPCM stereo (examples/rainbow-movie, Rainbow_Play/Rainbow_Service, Mode 2 Form 2 dual-copy recovery), YUV/DCT stream format, authoring with tools/rainbow, KING transfer setup and per-field re-arm, horizontal/vertical scrolling, layer mixing, and the emulator gates that prove a RAINBOW build works. Use for any RAINBOW background, sky, FMV, movie or cutscene player, scrolling RAINBOW layer, RAINBOW encoder/decoder bug, right-edge glitch, held/stuttering movie pictures, or black screen in a RAINBOW player.
---

# RAINBOW (HuC6271)

The RAINBOW is the HuC6271 motion-picture decoder: a full-screen YUV/DCT
background layer composited by the HuC6261. Typical uses: Doom's scrolling sky,
title backgrounds, FMV. It is **not** the HuC6273 — that chip exists only on the
PC-FXGA board. Transfer/scroll behaviour lives in the KING (HuC6272) manuals:
`DOCUMENTATION/ORIGINAL_JPN/C6272_2.WRI` §3.4.2 and the `C6272_1` register pages;
layer mixing in `C6261`. The English translations are a search aid; the Japanese
WRI wins on conflicts.

## 0. Start from a template, never from a blank file

| You want | Start from | Gate that proves it works |
|---|---|---|
| A still image or a panning background | `examples/rainbow-still/` | `PCFX_BIOS_DIR=… make validate` |
| **FMV / cutscene from an mp4/mkv**: 256×448 interlaced in 480i, RMV2, Mode 2 Form 2 (dual copy), beam-search KING ADPCM stereo, `Rainbow_Play` | `examples/rainbow-movie/` (drop the video into `input/`; §8) | `make validate` |
| FMV with sound (PCFV + MP2, 256×240, 4 sectors a frame, PSG output) | `vendor/pcfx_rainbow_mp2_adpcm/` (`pcfx_rainbow_mp2_startup_sync_package/` locally) | `PCFX_BIOS_DIR=… make validate VIDEO_IN=movie.mkv` |
| A sky behind a KING framebuffer | `vendor/doompcfx/platform/i_system_pcfx.c` | Doom's own captures + hardware |
| Only the asset | `tools/rainbow/rainbow.py image|video` | `rainbow.py inspect`, `test_rainbow.py` |

The still and PCFV templates build with `libpcfx` from the toolkit and were validated on
2026-09-22 with a freshly rebuilt `pcfx-headless` (§6); `rainbow-movie` builds with
libgamefx and was validated on 2026-12-15 (§8). Copy their runtime code
verbatim; every line of it exists because a simpler version failed.

## 1. Stream format (what the chip eats)

A 256×240 frame is **15 strips ("blocks") × 16 rasters**. Each strip holds 16
macroblock columns; each macroblock is four 8×8 Y blocks in A/B/C/D order
(top-left, bottom-left, top-right, bottom-right) plus one 8×8 U and one 8×8 V
block (2×2 subsampled).

Framing, from `MPCONV2.HLP`, C6272_2 §3.4.2(4), and retail streams:

```text
strip 0:     FF FF <size16 BE> <128B qtables> <entropy+alignment> <2B inner dummy> | 6B guard
strips 1-14: FF F8 <size16 BE> <entropy+alignment> <2B inner dummy>               | 6B guard
```

- `size` counts bytes **after** the 4-byte header: 128 table bytes on strip 0,
  entropy **as stored** (every entropy `FF` is stuffed as `FF 00` and **both
  bytes count**), zero alignment to a 16-bit boundary, and the 2-byte inner dummy.
- The HuC6271 decodes **every** declared byte, the inner dummy included. MPCONV and
  `tools/rainbow` write it as `00 00`, but retail encoders (Return to Zork, Queen of
  Queens) end the last Huffman code inside it; a decoder that subtracts the dummy from
  `size` turns those strips into black bars (pcfxemu 04fec17). Keep writing zeros; do
  not reject a stream because its dummy is nonzero.
- `size` is read **signed**: a type-`FF` header with bit 15 set (e.g. `0x8FFF`) is a
  quant-table-only header and the strip's own header follows (Chip-chan Kick!; pcfxemu
  fb55742). Never emit a strip of 32 KiB or more.
- The **6-byte guard** (three `0000H` words, C6272_2 §3.4.2(4)) is outside the
  size. KING may have prefetched KRAM data when a block ends; the guard makes that
  prefetch harmless because the HuC6271 ignores `0000H`.
- Every strip starts on a **word boundary** (even size).
- Block end (EOB) is the 5-bit code `0x1F`, not a JPEG `0x00` symbol.

Quality is a **rescale control**, not a table choice. The stream carries
MPCONV's **base** tables unchanged (MPCONV2.EXE data offsets `0x0902`/`0x0942`):

```text
luma base (natural order):          chroma base (natural order), element 0 = 12:
   4  3  4  5  6  6  7  7             12  4  5   7  19 131 254 254
   3  3  4  5  6  7  7 35              4  4  5   7  27 254 254 254
   4  4  5  5  6  7 11 59              4  5  7  11  99 254 254 254
   4  4  5  6  7 11 23 254             5  6  7  19 131 254 254 254
   5  5  6  7 11 35 67 254             7  7 11  99 254 254 254 254
   5  5  6  7 27 55 254 254            7 11 67 254 254 254 254 254
   6  6  7 11 59 75 254 254           11 99 254 254 254 254 254 254
   7  7 11 63 119 254 254 254        254 254 254 254 254 254 254 254
```

DC-Y symbols `0x10..0x1F` rescale both working tables in place
(`Ywork = clamp((Ybase*s)>>2)`, `UVwork` likewise except UV DC stays `base>>2`).
Per `MPCONV2.HLP` the compression rate is 0..15 and **smaller is higher quality
and larger output**. State persists across `FF F8` strip boundaries; a trailing
rescale after column 15 belongs to the next strip. DC-Y `0x0F` is the **null-run**
escape: black/neutral macroblocks filled with the programmed null colour. A
coefficient beyond category 9 is an encoder error — pick a coarser scale, never
clip. Encoder arithmetic is MPCONV2.EXE reverse engineering, not manual
text: integer RGB→YUV with chroma reduction, integer FDCT whose first pass
uses `0x15F2`, signed quantization against the base tables above, and
per-scale fit — a coefficient beyond category 9 rejects that scale, with
`auto` searching finest-first from 0 through 15.

## 2. Authoring (`tools/rainbow`)

`rainbow_codec.py` is **byte-identical** to Doom PC-FX's MPCONV-conformant
`gen_pcfx_rainbow_bg.py` (pinned by `tools/rainbow/test_rainbow.py`).

```bash
# Still: 256x240 PNG -> stream + C header (sizes, block count) + host preview.
python3 tools/rainbow/rainbow.py image title.png build/title.bin \
    --max-bytes 16384 --header build/title_rainbow.h \
    --preview build/title_host.png --report build/title.json

# Taller scrolling source, every strip independently decodable (§4):
python3 tools/rainbow/rainbow.py image tall.png build/tall.bin \
    --height 384 --independent-strips --header build/tall_rainbow.h

# Video -> PCFV0001 (<=4096 frames, fixed 4-sector slot per frame), MP2 audio:
python3 tools/rainbow/rainbow.py video clip.mkv clip.pcfv --fps 15 \
    --audio mp2 --audio-gain-db 8 --fit stretch --jobs 8

# Strict check of any stream/PCFV (framing + full entropy decode of all 16 columns):
python3 tools/rainbow/rainbow.py inspect clip.pcfv --frame 0 --preview build/f0.png

# Migrate a legacy (pre-MPCONV) PCFV without re-encoding (entropy bits kept):
python3 tools/rainbow/rainbow.py repair-legacy old.pcfv fixed.pcfv
```

- `--scale auto` (default) picks the **finest** scale that is legal and fits the
  budget: `--max-bytes` for a still (16384 = the hardware-confirmed single
  `eris_cd_read_kram` arm), the 4-sector slot for video. A PCFV frame always
  occupies its slot, so finer scales cost no bandwidth — only quality changes.
- 256×240 pixels are displayed as a **4:3 picture** (they are not square).
  `--fit stretch` is right for 4:3 sources; `contain`/`crop` fit against a 4:3
  frame. Fitting straight into 256×240 squashes a 4:3 movie to 256×192.
- MP2 is mono 16 kHz 32 kbit/s only; the player's 10-bit PSG output is quiet, so
  the shipped asset uses `--audio-gain-db 8`.
- `--max-strip-bytes` is for a limit **you measured**. The manuals give no
  universal per-strip ceiling (K-R bus arbitration depends on the workload).
- The `--preview` PNG uses a floating IDCT: good for "is the right picture
  there", never for colour sign-off or timing.

## 3. Runtime programming

Copy from the templates in §0. The rules, and why:

**Load only with KING SCSI DMA** (`eris_cd_read_kram`, or the player's own
count-0 DMA state machine). Doom and waifu observed that CPU KRAM writes do not
feed the decoder (the layer stays blank). `eris_cd_read_kram` is
hardware-confirmed for **one 16 KiB arm at KRAM word `0x08000`**
(`vendor/libpcfx/include/eris/cd.h`); larger arms/regions are unmeasured.

**Route pages first.** KING register `0x0F` uses a nibble per engine (SCSI D0,
BG D4, ADPCM D8, RAINBOW D12). The SCSI engine must write the page the RAINBOW
reads: `king_set_kram_pages(0,0,0,0)` in the templates; Doom parks RAINBOW+ADPCM
on page 1 and flips SCSI to page 1 only for the load. Program 4-Mbit KRAM mode
(`king_set_kram_mode(1)`) before any KRAM access. See [pcfx-kram-layout].

**Decoder ports `0x200..0x214`. Control `0x204`:** bit 0 enables the decoder, bit 1
selects **endless scroll**. Without bit 1 the horizontal counter is 9-bit and every
column past the 256-px line decodes black — so any layer that pans needs `3`. A
non-scrolling FMV (the PCFV player) runs with `1`; do not "fix" that.

```c
static void rainbow_setup(void)
{
    out_b(0x200, 0);        /* hscroll low  */
    out_b(0x202, 0);        /* hscroll bit 8 */
    out_h(0x208, 0xFF80);
    out_h(0x20C, 0);
    out_h(0x210, 0);
    out_h(0x214, 0);
    out_h(0x204, 3);        /* enable + endless scroll */
}
```

**Re-arm once per field, in raster 248..261, interrupt-atomic.** One arm decodes
exactly one field (`REG.40` control, `REG.41` KRAM word, `REG.42` start raster,
`REG.43` block count, `REG.44` raster monitor). The transfer starts 16 rasters
before display (start raster 6 for 240 lines, 15 blocks). An arm issued while the
field is still decoding aborts it (`REG.40 = 0` first). A timer IRQ inside any
KING `0x600`/`0x604` select/data pair corrupts the access on silicon; the
emulator performs KING accesses atomically and cannot show it.

```c
static void rainbow_rearm(void)
{
    int irq = irq_disable();
    king_reg16(0x40, 0x0000);
    king_reg32(0x41, RB_KRAM_WORD);
    king_reg16(0x42, 6);            /* transfer start raster */
    king_reg16(0x43, 15);           /* 16-raster blocks */
    king_reg16(0x44, 0x0000);
    king_reg16(0x40, 0x0001);
    irq_restore(irq);   /* needs vendor/libpcfx with the fix below */
}

/* Detect a new field by the raster counter WRAPPING, never by a threshold. */
unsigned r = raster_stable();                 /* double read, pcfx-frame-timing §1 */
if (r < last) armed = 0;
last = r;
if (!armed && r >= 248 && r <= 261) { rainbow_rearm(); armed = 1; }
```

`irq_restore(irq_disable())` is only a critical section with the fixed
`vendor/libpcfx` (`examples/012_irq_save_restore` prints PASS). liberis and older
libpcfx builds (including a stale `$V810GCC/lib/libpcfx.a`) return the raw
`0x1000` bit, so the pair always **enables** IRQs and clears the interrupt level:
a program with no handler starts taking interrupts at its first arm. Check with
`v810-objdump -d your.elf | grep -A6 '<_irq_disable>:'`: a `shr 12` means fixed.

**Layer mixing (C6261, R08–R09 and R0A–R0C):**

1. Every plane needs a **unique** priority 0..7 ("Do not assign the same value to
   multiple planes"). Priority 0 is the **bottom of the stack, not "hidden"**: a
   RAINBOW at priority 0 shows through every transparent pixel above it.
2. To hide the layer, clear its **plane-enable bit** (`tetsu_set_video_mode(...,
   rainbow_disp)`), and stop the decoder (`REG.40 = 0`).
3. `tetsu_init()` programs chroma-key max below min, which per C6261 disables the
   HuC6271 key: every RAINBOW pixel is opaque. Put it rearmost and let the KING
   plane's index-0 transparency reveal it (Doom's sky).
4. **Decode a field before enabling the plane.** An idle HuC6271 shows its last
   output; unfed RAINBOW is garbage on hardware.

**Frame waits come from the Tetsu raster counter** (port `0x300`, double read).
Never wait on the VDC status VD bit — see §7 and [pcfx-frame-timing].

## 4. Scrolling

**Horizontal.** With endless mode, `rainbow_set_hscroll(x)` (`0x200` low byte,
`0x202` bit 8) wraps at 256 and a 256-px stream pans seamlessly — measured in
`examples/rainbow-still` (1 px/field, 100 px over 100 fields) and Doom's sky.

**Vertical** is transfer addressing (`C6272_2.WRI` スクロール再生, asymmetric;
manual-derived, not yet exercised by a template here):

- **Upward, 0–15 lines:** change only the transfer-start raster (`REG.42`).
- **Upward, ≥16 lines:** move `REG.41` by whole 16-line blocks **and** adjust
  `REG.42` for the remainder (manual example: 23 lines up = next block's address,
  start raster = normal − 7).
- **Downward:** `REG.42` only, normal + N.
- **Changing direction between fields** is constrained by the 22.5-line
  inter-field blanking (N + M ≤ 22 for a downward-N field followed by upward-M).
  Re-read the WRI figure before implementing it.
- Use `--independent-strips` so any 16-line boundary is a valid start address
  (costs ~128 bytes per strip).

**Split playback:** program the first region, watch the split raster with
`REG.44`, then stage source/count for the next region.

## 5. KRAM and transfer budget

- 15 blocks per 240-line frame. Size the stream for the KRAM reserve **and** for
  the per-strip decode inside one 16-line window under your BG/SCSI/ADPCM load.
- The `image`/`video` `--report` JSON lists each strip's stored KRAM span
  (`strip_bytes` = `4 + size + 6`) and word offsets; the largest strip is the one that
  meets or misses the raster deadline.
- **The deadline drops the strip.** A strip whose compressed input has not all
  arrived over the K-BUS when its 16-raster window ends is shown **transparent**
  (HuC6271 manual; pcfxemu c65c9e2). It is not held into the next field. BG slots that
  fetch compete with RAINBOW for the K-BUS; a BG in mode 0 fetches nothing.

## 6. Verification ladder — do every rung, in order

| Rung | Command | Catches |
|---|---|---|
| 1 | `python3 tools/rainbow/test_rainbow.py` | encoder drift from MPCONV/Doom, framing, repair |
| 2 | `rainbow.py inspect <stream>` (and the template's `make cd`, which refuses a non-strict stream) | legacy/garbled streams before they reach a disc |
| 3 | **Fresh emulator**: `scripts/build-headless.sh` whenever `vendor/pcfxemu` changed (compare `ls -l toolchain/bin/pcfx-headless` with `git -C vendor/pcfxemu log -1 --format=%ci`) | validating against old decoder bugs |
| 4 | `make validate` in the template | black screen, hung boot, strip starvation, wrong pan, underflows, A/V drift |
| 5 | Real hardware | IRQ-in-KING-pair, bus timing, anything in [pcfx-emulator-testing] §7 |

Rung 4 reads the player's own counters (`g_video_frames_presented`, underflows,
`g_done`) from a RAM dump via the **linker map** (`tools/extract_pcfv_stats.py`)
— never hand-compute a global's address. A gate is only trusted after it has
**failed on a known-bad build** (a legacy stream, the old vblank wait); both
package gates were proven that way.

## 7. ANTI-PATTERNS — each one shipped here at least once

| Symptom | Cause | Fix |
|---|---|---|
| Glitched tiles on the **right side**, worse in busy scenes | Strip size counted **unstuffed** bytes (`size = 2 + logical_bytes`, comment "decoder consumes stuffed byte without counting it"), no word alignment, no inner dummy/guard. The decoder's byte budget runs out before the last macroblock columns | `size = tables + stuffed entropy + alignment + 2`; 6-byte guard after; re-encode with `tools/rainbow`, or `repair-legacy` |
| "It looked fine in the emulator" | old pcfxemu charged a stuffed `FF 00` as one byte (as lenient as the bug); the installed binary predated the fix | rebuild `pcfx-headless` (§6 rung 3), then re-test |
| Poor compression; black frame not much smaller | JPEG quality-scaled tables sent directly, no null runs, no rescale controls | MPCONV base tables + `0x10+s`, `0x0F` null runs, finest-scale search |
| Washed/clipped picture | float RGB→YUV/FDCT against a chip whose IDCT has 4× gain | MPCONV integer pipeline (`rainbow_codec.py`) |
| **Black screen after porting liberis → libpcfx**, CD DMA "stuck" | `wait_vblank()` polled VDC status `0x80000400` bit 5 (VD); VD is only raised while VDC CR bit 3 is set, and `vdc_setreg(chip, VDC_REG_CR, VDC_CR_BB)` wrote CR = 0x0080. The CD state machine only looked stuck because the loop that polls it never came back | Tetsu raster waits ([pcfx-frame-timing]); [pcfx-liberis-port] |
| Layer visible while "hidden", or noise band on hardware | priority 0 used as "hide"; duplicate priorities | unique priorities + plane-enable bit (§3) |
| Layer blank | armed once at init; or arm lands before the field's decode finished | per-field re-arm at 248..261 |
| Pan goes black past 256 | `0x204 = 1` | `0x204 = 3` |
| Loop pass 2 black for seconds, then 2× speed, silent | reopen kept per-pass state (`g_mp2_enabled`, `g_video_frames_presented`) | reset per-pass state in the open path; test `LOOP=1` past the first clip end |

If a new stream shows the right-side glitch, check in order: `rainbow.py
inspect`, emulator freshness, KRAM page routing (the decoder reading another
engine's page looks similar), then the per-strip deadline (§5).

## 8. Movies: `examples/rainbow-movie` (mp4/mkv → disc, RMV2 256×448 in 480i, Mode 2 Form 2)

Reused directly from **Time Gal PC-FX** (`src/rainbow_player.[ch]`, `src/rainbow_disc.[ch]`,
`tools/rainbow/field.c`, `king_adpcm_beam.c`, `checks.py`, `f2track.py`). Replaces the old
RMV1 3-bank player (`Play_Video` / `Rainbow_Open`). **Start here for any FMV, intro or
cutscene**; do not write a player from scratch.

### 8.1 Quick start (copy-paste)

```sh
cp intro.mkv examples/rainbow-movie/input/       # mp4/mkv/mov/webm; no spaces in the name (Make)
make -C examples/rainbow-movie                   # encode RMV2 + build + link track 3: build/rainbow_movie.cue
make -C examples/rainbow-movie validate          # check __end < 0x1F0000 + headless emulator gate (8.5)
```

Make knobs:
- `MOVIE_MODE=2` (default): raw `MODE2/2352` XA Form 2 movie track (2324 B payload, EDC).
  `MOVIE_MODE=1`: raw `MODE1/2352` fallback (2048 B payload, EDC + P/Q parity).
- `SECTORS=9` (default for Form 2; `10.25` for Mode 1): target video sectors per drawing.
- `DRIVE_RATE=142`: streaming rate budget in sectors/s.
- `MOVIE_COPIES=2` (default): writes the movie track twice back-to-back for recovery.
- `FIT=contain|stretch|crop`, `GAIN_DB=`, `AUDIO=0`, `MAX_SECONDS=` (quick tests).

Encoder alone (writes `movie.rmv` and a C header with the RMV2 header + per-group checksums):

```sh
python3 tools/rainbow/rainbow_movie.py IN.mkv build/movie.rmv \
  --sector-bytes 2324 --sectors 9 --drive-rate 142 --copies 2 --cold \
  --header build/movie_header.h --preview build/movie_preview.png --report build/movie.json
```

In your own program:
1. Copy `examples/rainbow-movie/src/rainbow_player.[ch]` and `rainbow_disc.[ch]` into `src/`.
2. Add `CD_FINISH = PYTHONPATH=$(ROOT)/tools/disc $(PYTHON) $(ROOT)/tools/rainbow/f2track.py $(abspath $(DISC_CUE)) $(abspath build/movie.rmv)` to your `Makefile` so every relink appends track 3.
3. Verify in the linker map that `__end < 0x1F0000` (the RAM read-ahead lives in `.bss`).
4. Include `movie_header.h` and `rainbow_player.h`, implement the 4 required callbacks, and run:

```c
/* Required callbacks (called from the field interrupt): */
int  Game_Field(unsigned field) { return 0; }   /* return nonzero to stop playback */
int  Game_Buffering(void)       { return 0; }   /* called while held on a missing chunk */
void Game_Switch(void)          {}              /* after first field's RAINBOW transfer is armed */
void Game_Idle(void)            {}              /* while no movie is playing */

/* Playback (see examples/rainbow-movie/src/main.c for RUN-to-skip): */
Rainbow_Init(BINARY_LBA_MYGAME_PROGRAM_BIN - 2u);       /* data track's first sector as linked */
Rainbow_SetCopy(MOVIE_COPY_SECTORS);                    /* 0 if MOVIE_COPIES=1 */
uint32_t lba = Rainbow_Locate(0u, MOVIE_SECTOR_BYTES);  /* TOC lookup for track 3 */
if (Rainbow_Play(g_movie_header, lba, 1) == RAINBOW_OK) {
    while (Rainbow_Service() != 0) {
        /* pumps chunks into KRAM ring + RAM read-ahead */
    }
}
Rainbow_Stop(1);
```

For seamless back-to-back movies, omit `--cold` on queued movies and call
`Rainbow_Queue(next_header, next_lba)` while the current movie plays. `Rainbow_Init` clears
KRAM and turns KING BGs off: set your display up again afterwards.

### 8.2 Format and encoder (`RMV2`, `tools/rainbow/rainbow_movie.py`)

- **Picture**: 29.97 Hz frames scaled to **256×448** (14 RAINBOW 16-line strips per field,
  centered in 256×480 with 8 black lines top and bottom), lightly filtered vertically with
  weights `(1, 14, 1) / 16` to reduce interlace flicker, split into even and odd fields.
- **Native encoder (`tools/rainbow/field.c`)**: DC/AC trellis quantization, RAINBOW NULL runs
  for black 16×16 tiles, block-edge refinement, and odd fields coded with `0.4` of the even
  field's coding error to reduce inter-field shimmer. Adaptive holds keep drawings crisp.
- **Sound**: KING ADPCM **rate code 0 = 31468.5 Hz = exactly 525 samples/field** (same
  crystal as the field clock — picture and sound cannot drift). Voice 0 left, voice 1 right.
  Encoded by **`tools/rainbow/king_adpcm_beam.c`** (beam search, `--land` ends in decoder
  reset state `(0, 0)` so chained movies decode cleanly).
- **RMV2 header** (baked into `g_movie_header[]` in RAM by `--header`):
  `RMV2`, pictures (4-field timing slots), chunks, header_sectors, rate (`0xFFFF` = none),
  slot_words, video_budget; 16-byte chunk rows; **8 bytes per picture** (four 16-bit offsets
  per 4-field slot, in 32-bit units); followed by per-8-sector-group 32-bit checksums
  (`tools/rainbow/checks.py`, 16 sums per chunk stride).
- **Track 3 (`tools/rainbow/f2track.py`)**: raw 2352-byte `MODE2/2352` XA Form 2 (2324 B
  payload + EDC) by default, or `MODE1/2352` (2048 B + EDC + P/Q parity). Writes
  `MOVIE_COPIES=2` copies back-to-back.

### 8.3 Player architecture (`src/rainbow_player.c`) — and why each piece is there

| Piece | Rule | Why |
|---|---|---|
| Single KRAM ring buffer (376 Form 2 sectors) | page 0 `0x00000–0x3FFFF`, page 1 `0x00000–0x2AF5F`; staging `0x2AF60–0x2F7FF`; scratch `0x2F800–0x2FFFF` | chunks go in as soon as their place is free; pictures show as soon as their own 8-sector groups verify (no waiting for whole chunk) |
| 1.51 MB main RAM read-ahead | 648 Form 2 sectors in `.bss` (`__end` **must** stay below BIOS work area `0x1F0000`) | absorbs drive stalls/retries; CPU moves chunks to KRAM and verifies every group (also inside `Disc_SetIdle` during slow drive waits) |
| Per-group checksums + dual copy | `checks.py` prefix-sum-of-prefix-sums checked per 8-sector DMA; media errors switch to copy 2 (`Rainbow_SetCopy`) | XA Form 2 has no hardware ECC; damaged sectors are repaired or switched away from instead of showing bands |
| Underrun recovery | field IRQ holds movie clock & stops voices at first missing picture; resumes on an even field once buffered | prevents audio ring wrap/replay during long drive stalls |
| Lost-chunk skip | after a read fails on both copies or holds past 90 fields, skip missing chunk, release its KRAM space, output silence | prevents permanent playback freeze |
| KING raster interrupt at **line 2** (level 13), transfer start raster **14**, **14 blocks** | re-arm every field with the due record for `tetsu_get_field()` parity; restore KING select on exit | 14 strips start 8 rasters lower than full 15-strip field (8 black lines top and bottom) |
| ADPCM rings in page 1 (`0x30000` / `0x38000`, 32K words each) | ring mode, 525 words/picture/channel; reset sampled at −HSYNC | waits two raster steps between reset and release |
| Byte-at-a-time SCSI (`rainbow_disc.c`) + counted KING DMA | **never call libgamefx `eris_scsi_*` / `eris_cd_read*` while a movie plays** | long interrupts-off stretches delay the field IRQ visibly on hardware |
| Stop sound timer around CPU PIO reads | prevents bus poisoning on real consoles (`pcfxemu docs/king-pio-read-erratum.md`) | hardware erratum |

### 8.4 Finding the movie: the drive's TOC first

`Rainbow_Locate(0u, MOVIE_SECTOR_BYTES)` reads the drive's TOC (`READ TOC`, MSF, validated)
and finds the separate movie track (track 3) by its first data track index, whatever pregaps
a pressing plant adds or drops. `g_rainbow_stats.found_by`: 1 TOC, 2 linked, 3 searched.

### 8.5 Gate and measurements

`make validate` runs:
1. `check-map`: verifies `__end < 0x1F0000` in the linker map.
2. `tools/rainbow/validate_movie.py`: runs `pcfx-headless` over the full movie, reads 16
   words of `g_rainbow_stats` (through the linker map; `pcfx-headless` accepts at most 16
   `--ram-word` flags), and checks: `found_by=toc`, all pictures shown, `held_fields == 0`,
   `late_sound_chunks == 0`, `failed_reads == 0`, `lost_chunks == 0`, stereo audio RMS, and
   mid-movie screenshot MAE against the host decode.

**Note**: `pcfx-headless` verifies what `pcfxemu` implements; always confirm on real
hardware for release claims.

### 8.6 Anti-patterns for movies

| Symptom | Cause | Fix |
|---|---|---|
| Compile error: `undefined reference to Game_Field` / `Game_Buffering` / `Game_Switch` / `Game_Idle` | missing callbacks required by Time Gal's `rainbow_player.c` | copy the 4 callbacks from `examples/rainbow-movie/src/main.c` |
| Linker error or BIOS crash with RAM read-ahead | program `__end >= 0x1F0000` overlaps BIOS work area | run `make check-map`; shrink your program or `RB_RAM_SECTORS` |
| Pictures hold / stutter, sound fine | stream over drive rate (`DRIVE_RATE`) | lower `SECTORS` (e.g. `8` for Form 2, `9` for Mode 1) |
| Bands or corrupted tiles on burned/scratched Form 2 disc | missing checksum header or single copy | pass `--header` to `rainbow_movie.py`, keep `MOVIE_COPIES=2` |
| Black band or dropped field during reads | calling `eris_scsi_*` / `eris_cd_read*` during playback | use `rainbow_disc.c`'s byte-at-a-time routines |
| `validate_movie.py` fails with `Invalid --ram-word offset` | more than 16 `--ram-word` flags passed to `pcfx-headless` | keep `--ram-word` count `<= 16` |
| Sound and picture drift apart over minutes | sound at 32000 Hz or 15.000 fps | 31468.5 Hz (525/field) and 30000/1001 Hz field pairs |

## Related

[pcfx-frame-timing] (raster waits) · [pcfx-kram-layout] (pages) ·
[pcfx-liberis-port] (API mapping traps) · [pcfx-regression-triage] (worked
before, broken now) · [pcfx-cd-assets] · [pcfx-emulator-testing] ·
[pcfx-yuv-palette] · `tools/rainbow/PROVENANCE.md` ·
`tools/large-game/doom/gen_pcfx_rainbow_bg.py` (Doom's encoder, same bytes).
