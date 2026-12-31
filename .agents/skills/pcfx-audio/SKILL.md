---
name: pcfx-audio
description: PC-FX sound - KING ADPCM sample playback (channels, KRAM banks, rates), streaming stereo ADPCM rings (movie sound, 31468.5 Hz = 525 samples a field, the king-adpcm-enc encoder), PSG channel 2 clicks and LFO reset, and CD-DA music (the D8 seek-and-pause, D9 play method proven on consoles, driver to copy). Use when adding sound effects or music, when CD music is silent, late, the wrong track, stops after a load or freezes the game, when audio plays at the wrong pitch or as garbage, or when audio and graphics fight over KRAM.
---

# Audio

Three practical sound sources on the PC-FX:

- **KING ADPCM** — 2 channels of ADPCM streamed from KRAM. Use for sound effects.
- **CD-DA** — redbook audio tracks played by the CD drive. Use for music. Costs no CPU
  and no RAM, but you cannot play a track while streaming data from the same drive.
- **SoundBox PSG** — wavetable tones and noise. See `examples/psg-game` and §0.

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


## 0. PSG channel 2 clicks after reset

For ordinary tones initialize these global registers **before uploading waves**.
The HuC6230 manual numbers channels from 1, so channel 2 uses selector 1.

```c
/* <pcfx/sound.h>, libgamefx */
psg_set_lfo_control(0, 0);  /* R09, out.b 0 to 0x112 */
psg_set_lfo_freq(1);        /* R08, out.b 1 to 0x110 */
```

C6230 R08 forbids zero. R09 is undefined after reset. Bit 7 (LF TRG) holds
channel 2 at wave address zero. Bits 1..0 select modulation depth for channel 1
(0 disables modulation). Clear the whole byte to release the hold and disable
modulation. If the wave was uploaded while held, release and reload it.

On a console, missing R09 initialization left channel 2 clicking while other
tones worked. Cold boot and play a sustained tone with `psg_set_channel(1)`.
Check the linked disassembly if it fails. The legacy libpcfx helper writes
`0x114`, which misses R09. Rebuild the pinned libgamefx with
`./scripts/build-sdk.sh` and relink. pcfxemu models a held reset with R09 =
`0x80`. Hardware has no guaranteed R09 reset value.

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

Two ways, one method. Do not write a third driver.

- **libgamefx's `eris_cdda_music_*`**: the normal choice. `examples/cdda-libgamefx/`.
- **`cd_music.c` / `cd_music.h` to copy**, `examples/cdda-lowlevel/`: every command in view. For a project on another library, or one that must
  change the driver (raster windows, its own reads on the same bus).

**Look at the header first**: `eris/cdda.h` must have `eris_cdda_music_pump_fields`. A libgamefx without it, and every libpcfx, has the old player: `D8`
with PLAY = 1, `D9` right behind it, waiting for the drive inside the frame. Music that is late, silent or freezes the game comes from
there: use `cd_music.c`.

A libgamefx from before 2026-12-31 (`eris/cd.h` has no `eris_cd_resets`), and a copy of `cd_music.c` from then, have the method but **hand the command over
in one go**: one pump in every few hundred takes most of a field, and a game drops it (rule 4). Update them.

```c
eris_cdda_music_init();                                 /* once; reads the TOC */
eris_cdda_music_play(eris_cdda_first_track(), 1);       /* a request: track, loop */
for (;;) { wait_field(); fields++; eris_cdda_music_pump_fields(fields); /* game */ }

eris_cdda_before_read();                                /* round EVERY data read */
eris_cd_read(lba, buffer, bytes);
eris_cdda_notify_cd_read();                             /* goes on from where it was */
```

`cd_music.c` has the same calls as `cd_music_init`, `_play`, `_first`, `_pump`, `_before_read`, `_after_read`. `eris_cdda_play` / `eris_cdda_stop` wait
for the drive, up to seconds: only for programs without a frame loop.

The method is that of three games whose music plays on a console (reported by their author, 2026-12): Rusty, Z-Fighter,
FE_game. NEC's command manual describes the pair (SCSICMD, "AUDIO PLAY", method 3). The two versions here have run in
the emulator only.

### The sequence

| When | Send | CDB |
|---|---|---|
| a track is wanted | `D8`, seek and **stay paused** | `D8 00 MM SS FF 00 00 00 00 40` |
| the `D8` has **answered** (the head is there) | `D9`, play up to this address | `D9 04 MM SS FF 00 00 00 00 40` |
| the `D9` has answered, 8 fields later | `DD`, what plays? | `DD 0A 00 ...`, 10 bytes back |
| nothing is wanted any more | mute, then `DA` | `DA 00 ...` |

- `MM SS FF` is BCD, absolute time (LBA + 150), out of the drive's TOC (`DE`). Without a TOC: byte 2 = the track in BCD, byte 9 = `80`.
- `D9` byte 1: 4 = the drive repeats from the `D8`'s address by itself, for ever; 3 = stereo, once. 0 is **silent**, 1 is left only, 2 right only.
- The `D9`'s address is 2 sectors before the next track: a drive that stops late does not play its first note.
- `DD` answer: byte 0: 0 plays, 1 still, 2 paused, 3 stopped; byte 2: track (BCD); 4 to 6: M:S:F into the track.

### The rules, and what breaking each one did

1. **Send the `D9` only after the `D8`'s status.** That status comes when the head has arrived: 10 fields in the emulator, up to 399
   seen with a burned disc. A fixed delay is not a substitute. `D9` straight after `D8`: refused, silence; or a lone `D9` resumed the old track.
2. **Repeat a refused `D9` by itself.** Sending the pair again starts the seek again, so the next `D9` is refused too: "it tries, fails, gives up".
3. **Send nothing during a seek**, no `DD` either. `D8` PLAY = 1 with `DD` polling: a dropped `D8` cost 15 s of silence (emulator).
4. **Never wait for the drive in the frame**, in neither direction.
   - *Sending:* the drive takes some 80 display lines from the selection to its first byte, up to 13 ms while it plays. Select it, return,
     and go on in the next pump (selected? then each byte as `REQ` comes): the handshake stands still as long as you like. Giving the ten
     bytes in one call cost up to 229 of a field's 263 lines, 253 with CD-R timing; in steps, 5. Rusty's steps run on a console (its author).
   - *Receiving:* take `DATA IN` bytes while they come at once and return: the status follows the last byte some 150 lines later.
   - `eris_scsi_command` waits for both, even before `eris_scsi_status` is called.
   - Look at port `0x602` once per pump, and accept answers for 20 s after a `D8` or `D9`. A time limit for the send must not fire just because
     the program did not pump for a while: count its stalled tries too.
   - The first call that reads data while a command is half sent has to finish it, not drop it: a drive left in the `COMMAND` phase keeps the bus.
5. **Interrupts off for one KING select/data pair at a time**, never for a wait: raster interrupts came late and the picture went black.
   Leave register `0x0E` selected afterwards, so that a KRAM stream that goes on cannot write to a SCSI register.
6. **Bracket every data read** (above). One drive: a read ends the music. Start again 8 fields after the read's **end**.
7. **Mute with the volume, at once**, when a track is dropped; the drive follows later. Open it with the `D9`, not after its answer, or the first note is cut.
8. **Ask `DD` rarely** (every 600 fields; it can cost a field or two) and not in the last 150 fields of a track played once: the drive may hang on it.
9. **Every command has a time limit, and giving up frees the bus**: take what is offered, reset only if BSY stays, then TEST UNIT READY until good. [pcfx-cd-assets] §10. Limit resets **in a row**, not for the whole run: a count that
   is never cleared leaves the fifth hang of an evening for good.
10. **Never silent for good**: after 4 failed starts rest 10 s, then try again.
11. **SET STOP-TIME 0** (`DB`) after the TOC and after a reset: else the motor stops when idle and the next start takes seconds.

Track numbers: in the default disc, 1 is the spoken warning, 2 the data, music starts at 3. Use `eris_cdda_first_track() + n`, not a constant.

Tracks: 44.1 kHz stereo WAVs in `CDDA_DIR`. Put 2 s of silence at the end of a track played **once**, so that a late stop is not heard. For a
looped track mode 4 seeks back, which is a short gap: fade the end out, or use an ADPCM ring (§1b) if the loop must be seamless.
Do not hide the seek behind an ADPCM opening: two players, two volume curves, an audible splice (tried and removed).

### Checking it

```sh
PCFXEMU_CD_TRACE=1 pcfx-headless --pcfx --frames 3000 --wav out.wav game.cue     # d8 00.. , d9 04.. , one dd
PCFXEMU_CD_MEDIA=cdr ...                                                         # burned disc's seeks
PCFX_CD_HANG=d8:1 ...    PCFX_CD_HANG=d9:1 ...    PCFX_CD_HANG=dd:1 ...          # must recover
```

Build a disc with a different tone in each track: the WAV then proves *which* track plays. Count fields in RAM (`--ram-word`): the
count must not stop during a seek. The emulator takes a `D9` that a console refuses, so a pass does not prove the order of
commands: read the trace, and see that the `D9` comes after the `D8`'s status.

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

`examples/cdda-libgamefx/`, `examples/cdda-lowlevel/` (CD-DA) · [pcfx-kram-layout] · [pcfx-cd-assets] · [pcfx-emulator-testing].
Reference: `vendor/libpcfx/docs/RETAIL_SCSI_TRACE.md`,
`vendor/doompcfx/` plus the bundled `PCFX_Skills/pcfx-audio/SKILL.md`.
