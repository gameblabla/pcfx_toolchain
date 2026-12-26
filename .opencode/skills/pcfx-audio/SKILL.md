---
name: pcfx-audio
description: PC-FX sound - KING ADPCM sample playback (channels, KRAM banks, rates), streaming stereo ADPCM rings (movie sound, 31468.5 Hz = 525 samples a field, the king-adpcm-enc encoder), the PSG/soundbox, and CD-DA music via the SCSI/CD path. Use when adding sound effects or music, when audio plays at the wrong pitch or as garbage, or when audio and graphics fight over KRAM.
---

# Audio

Two practical sound sources on the PC-FX:

- **KING ADPCM** — 2 channels of ADPCM streamed from KRAM. Use for sound effects.
- **CD-DA** — redbook audio tracks played by the CD drive. Use for music. Costs no CPU
  and no RAM, but you cannot play a track while streaming data from the same drive.

(There is also a PC-Engine-style PSG in the soundbox — `pcfx/sound.h`,
`vendor/libpcfx/examples/psg`. Cheap, but limited.)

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


## 1. ADPCM sound effects

Samples live in **KRAM**, on whichever page `king_set_kram_pages(..., adpcm)` selects.
Per channel, KING registers give a start, end and half-buffer address:

| Register | Meaning |
|---|---|
| `0x50` | `KS_MODE` |
| `0x51` / `0x52` | `KS_CR0` / `KS_CR1` — control |
| `0x53` | `KS_STAT` — status |
| `0x58` / `0x59` / `0x5a` | channel 0 START / END / HALF address |
| `0x5c` / `0x5d` / `0x5e` | channel 1 START / END / HALF address |

The play address auto-increments START → END; the HALF address raises an IRQ at the
midpoint so you can refill the other half for streaming playback.

Practical shape used by doom-pcfx: bake all effects into **one bank**, indexed by sound
id, upload it to KRAM once at load time, and for each trigger point a channel at that
sample's start/end. No per-effect allocation at runtime.

**Playback rate.** doom-pcfx hard-codes 8 kHz and flags it as unverified — a wrong rate
means every effect plays at the wrong pitch. If pitch sounds off, confirm the rate encoding
against `vendor/pcfxemu/mednafen/pcfx/king.c` rather than trusting a constant, and check with
`pcfx-headless --wav out.wav` against the source sample.

**What a console does with it** (measured 2026-12-26, `vendor/pcfxemu/docs/HUC6230_ADPCM_MEASURED.md`;
use a pcfxemu with that model, older ones play all of this clean):

- **Reset BOTH decoders (`0x30`) before a sound whenever the other channel is silent.** One
  count for both channels says which of a word's four codes comes next. A change of rate puts it
  out of step and a reset of one channel does not mend it: every word is then played in the
  wrong order, muffled and hoarse. Never change the rate while a channel plays.
- **With interpolation the level arrives at all of a code's change** at every rate. Encoders that
  add `delta >> rate` 2^rate times (ours until then) drift at rates 1..3.
- The D/A converter has 10 bits; behind it is a low-pass: -0.5 dB at 7 kHz, -2.8 at 10, -12 at 15.
  Highs can be raised beforehand to make up for it and for the interpolation (at 15.7 kHz: Rusty's
  `port/pcfx/host/mkscene.py`, `console()`).

**KRAM budget.** The sample bank shares the page with your framebuffer and RAINBOW —
this is a real constraint, not a theoretical one (doom-pcfx had ~1389 words of margin).
Add a `_Static_assert` on the bank size. See [pcfx-kram-layout].

## 1b. Streaming stereo ADPCM (movies, long music): `examples/rainbow-movie`

The RAINBOW movie player streams both voices as **rings** in KRAM page 1 while the CD
reads video; the shape (XenoSaga `movie.c`, emulator-verified, not yet on a console):

| Step | Registers / calls |
|---|---|
| reset both decoders, wait **two raster steps** (a reset is sampled at −HSYNC), release | `adpcm_set_control(rate, 1, 1, 1, 1)` → wait → `adpcm_set_control(rate, 1, 1, 0, 0)` |
| ring mode, no interrupts | `0x51` / `0x52` = 1 |
| ring bounds per voice | `0x58`/`0x5C` = start >> 8; `0x59`/`0x5D` = end word (32-bit write); `0x5A`/`0x5E` = (start + len/2) >> 6 |
| pan | `adpcm_set_volume(0, 63, 0)` (left), `adpcm_set_volume(1, 0, 63)` (right) |
| start both on one field | `0x50` = `3 \| rate << 2` from the field interrupt that shows picture 0 |
| stop | `0x50` = 0, `0x51`/`0x52` = 0, decoders held in reset, read `0x53` |

- **Rate code 0 = 31468.5 Hz = exactly 525 samples a field** (master clock / 682.5:
  the field clock's own crystal, so sound and a field-timed picture cannot drift). Rate 1 is
  half. Resample with soxr to 31469 Hz.
- Refill: the CPU copies each chunk's sound into the ring at its place in the stream
  (`sum of earlier chunks' words mod ring length`), never more than three chunks ahead of
  the voice; a chunk copied after its time counts as **late sound** (the gate checks 0).
- Encoder (movies / high quality): `tools/rainbow/king_adpcm_beam.c` (beam-search encoder
  with `--land`, ~2.1 dB higher SNR at rate code 0 and ~9.9 dB at rate code 1 than greedy;
  ends cleanly in reset state `(0, 0)` for seamless movie chaining). Greedy encoder:
  `tools/rainbow/king_adpcm_enc.c` (`toolchain/bin/king-adpcm-enc RATE [--normalize]
  < mono.s16le > out`, at rate 0 byte-identical to FE_game's `adpcm_enc`, whose
  rates 1..3 drift on a console).
- Note: in Time Gal's `examples/rainbow-movie/src/rainbow_player.c`, the ADPCM rings live at
  KRAM page 1 words `0x30000` (left) and `0x38000` (right), 32K words each.
- Check stereo with `pcfx-headless --wav`: an FFT of each channel against the source (the
  example's test clip puts 440 Hz left, 660 Hz right).

## 2. CD-DA music

libpcfx has a resilient CD-DA API (`src/cdda.c`). The hard-won details, from libpcfx's
own commit history — this took many iterations against real hardware:

- **Track numbers are sent as BCD, not binary** (`cdda: send track numbers as BCD`).
  This was fixed *after* an earlier commit sent them as binary; sending binary silently
  plays the wrong track or nothing.
- Start playback with the BIOS's **single `D8`** command, retrying `D9` alone
  (`cdda: start playback with the BIOS's single D8`).
- Match the known-good NEC audio command sequence exactly. Improvised sequences worked in
  the emulator and failed on hardware.
- **Act on the drive's returned status** rather than assuming a command took effect; a
  play command can be swallowed.

Use the library's API rather than issuing SCSI commands yourself.

### In-game track changes must not wait out the seek

An emulator comparison on 2026-09-30 showed that pumping a music manager once per
frame is insufficient if its transport is synchronous. libpcfx's
`eris_scsi_command()` waits for the next REQ after the final CDB byte; a D8 seek
can hold that wait for many video fields. In the same 100-field window, the
synchronous build completed 84 game updates and had not finished switching;
the cooperative port completed 100, accepted track 10 and its D9 bound, and
captured audible PCM. Returning to the stage track also completed 100/100.

The nonblocking pattern retains the SDK's BCD D8/D9/DA protocol and timer guards,
drains status/message across frames, and caps each pump at 64 polls. Requests do not
imply accepted playback. Drain an outstanding command before applying a replacement
request, and remember what an accepted superseded command did to the physical drive.
Retry refused D9 alone, without re-seeking with D8.

This frame-spanning transport is **not silicon-verified**. The emulator experiment used
a resident program with no runtime CD reads. A streaming game must serialize its data
loader with the asynchronous bus owner. Preserve the SDK's hardware-tested audio command
sequence; do not fix a gameplay freeze by shortening the seek timeout, discarding an
unconsumed status, or moving the blocking call later in the same frame.

## 3. Audio and the rest of the machine

- **Pause the interval timer across every CD operation.** libpcfx shipped
  `cd/cdda: pause the interval timer across EVERY CD operation (IRQ-vs-KING corruption)` —
  a timer IRQ landing inside a KING/CD sequence corrupts it.
- **Keep KING runs interrupt-atomic** — doom-pcfx made ADPCM and RAINBOW KING runs atomic
  to stop real-hardware garble. See [pcfx-kram-layout].
- **Disarm KING SCSI DMA (register `0x0B`) at every teardown**, or a later transfer
  inherits a live DMA arm.
- A resident audio/SCSI poll can be surprisingly expensive: doom-pcfx's profiler found
  `_eris_low_scsi_command` burning **~15% of all cycles** on a level with no CD activity.
  If you are hunting for frame time, check whether your audio layer is polling.
- ADPCM reads KRAM continuously while playing — it is a competing reader for KRAM
  bandwidth, and a wrong page bit makes it read your framebuffer as audio (loud garbage).

## 4. Verifying audio

```bash
"$PCFXEMU" --bios-dir "$PCFX_BIOS_DIR" --pcfx --frames 2400 \
    --wav out.wav --commands commands.txt game.cue
```

Compare length and pitch against the source sample. Audio is one of the areas where the
emulator is least authoritative — treat a clean emulator capture as necessary, not
sufficient. See [pcfx-emulator-testing] §7.

## Related

[pcfx-kram-layout] · [pcfx-cd-assets] · [pcfx-emulator-testing].
Reference: `vendor/libpcfx/docs/RETAIL_SCSI_TRACE.md`,
`vendor/doompcfx/` plus the bundled `PCFX_Skills/pcfx-audio/SKILL.md`.
