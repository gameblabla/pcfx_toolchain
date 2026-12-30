---
name: pcfx-chiptune-convert
description: Convert retro chiptune, FM, and PSG music (PC-98 OPN/OPNA PMD/FMP/MML, VGM/VGZ, S98, MOD/NSF/HES/SPC, or WAV/FLAC stems) into PC-FX playback formats — CD-DA Redbook tracks, streaming stereo KING ADPCM rings (31468.5 Hz / 15734.25 Hz), or resident ADPCM SFX banks — using the bundled offline tools/audio/chiptune_convert.py helper.
---

# Converting Chiptune & Retro Audio for PC-FX

Use this skill alongside `pcfx-audio` whenever bringing music or sound effects from
another platform (such as PC-98 OPN/OPNA, PC Engine, NES, SNES, Mega Drive, or tracker
files) onto PC-FX.

The bundled offline helper lives at:
`tools/audio/chiptune_convert.py` (uses Python stdlib + `ffmpeg`/`sox`, optional
`numpy` for loop analysis, and optional `toolchain/bin/king-adpcm-enc` or
`king-adpcm-beam` from `tools/rainbow/`).

---

## 1. Choose the Right PC-FX Audio Target

| Target format | Best for | Pros | Constraints |
|---|---|---|---|
| **CD-DA (Redbook WAV)** `44.1 kHz, 16-bit stereo PCM` | Full-fidelity FM/OPN/OPNA/tracker BGM when gameplay does **not** stream from CD | Zero CPU, zero KRAM, lossless 16-bit stereo | Any CD data read **rewinds active CD-DA**; track numbers must be BCD |
| **KING ADPCM streaming ring** `rate 0 = 31468.5 Hz` (525 samples/field) or `rate 1 = 15734.25 Hz` | BGM during CD streaming / FMV, or tightly looped music with no CD-DA seek delay | Leaves CD drive free (or streams interleaved); low CPU | Shares KRAM page with graphics/RAINBOW; 4-bit ADPCM has mild quantization noise |
| **Resident ADPCM SFX bank** (single packed KRAM blob) | Short sound effects (hits, jumps, menus, explosions) | Instant zero-seek trigger; never touches CD-DA | Must fit remaining KRAM page budget (`_Static_assert`) |
| **HuC6280 PSG** | Minimalist bleeps, UI ticks, tiny resident fallback tunes | Zero KRAM | Only simple waveforms; poor substitute for OPN/OPNA FM |

**Rule of thumb:** for a PC-98/16-bit action port where stages load once at stage start
and then stay resident in 2 MB RAM + KRAM/VRAM, use **CD-DA for BGM** + **one resident
KING ADPCM bank for SFX**. Use **ADPCM streaming rings** only if you must stream data
or FMV while music plays.

---

## 2. Two-Stage Offline Pipeline

Because formats like PMD/FMP/MML/VGM/S98/SPC/MOD need format-specific renderers, keep
the pipeline strictly two-stage:

### Stage A: Render source chiptune -> lossless reference WAV
For **PC-98 disk extracts** (`.hdi`/`.fdi`/`.hdm` or packed archives), first scan for
music files and embedded **MIDI (`MThd`), S98, VGM, or PMD** headers using the
bundled stdlib helper:
```sh
python3 tools/pc98/pc98_music_scan.py scan build/extracted --include-strings
python3 tools/pc98/pc98_music_scan.py extract-midi archive.pak -o build/midi
python3 tools/pc98/pc98_music_scan.py pmd-info track.m
```

Render with whatever accurate offline player is available on the host (e.g. `vgmplay`,
`vgm2wav`, `pmdwin`, `fmp`, `fmplayer`, `fluidsynth`/`timidity` for MIDI, `openmpt`,
`gme`, or `ffmpeg` for standard audio formats) at **44100 Hz (or 48000 Hz), 16-bit
stereo PCM**, capturing at least **2 full loops** for BGM so loop boundaries can be
chosen cleanly.

Check whether external renderers are present:
```sh
which ffmpeg sox vgm2wav vgmplay openmpt123 2>/dev/null
```

### Stage B: Convert & validate for PC-FX with `tools/audio/chiptune_convert.py`

**Inspect any WAV/audio file (peak, RMS, DC offset, clipping, KRAM cost):**
```sh
python3 tools/audio/chiptune_convert.py inspect path/to/track.wav
```

**Produce a CD-DA Redbook track (44.1 kHz, 16-bit stereo PCM, normalized):**
```sh
python3 tools/audio/chiptune_convert.py to-cdda input.wav build/cdda/01_stage1.wav \
    --normalize -1.0 --loop-fade 0.0
```
Put sorted WAVs into your project's `CDDA_DIR` and run `make cd CDDA_DIR=build/cdda`
(`scripts/pcfx-rules.mk` handles track 1 warning, track 2 data, track 3+ music).

**Find a clean seamless loop point in a multi-loop capture:**
```sh
python3 tools/audio/chiptune_convert.py find-loop input.wav --min-len 10.0
```

**Produce KING ADPCM stereo (rate 0 = 31468.5 Hz, rate 1 = 15734.25 Hz):**
```sh
python3 tools/audio/chiptune_convert.py to-adpcm input.wav build/adpcm/stage1 \
    --rate 0 --stereo --encoder beam --normalize -1.0
```
Notes:
- `--rate 0` resamples to `31469` Hz (matches `525` samples/field = zero clock drift
  on PC-FX; see `pcfx-audio §1b`).
- `--rate 1` resamples to `15734` Hz (half bandwidth, half KRAM — good for SFX or tight
  KRAM budgets).
- The beam encoder is fed at `31469` Hz at either rate (it scores every output sample); the
  script does that, fades the last 5 ms and adds silence so that `--land` finds its way to zero.
- How a console plays ADPCM (reset both channels, low-pass, 10 bits): `pcfx-audio §1`.
- Prefer `king_adpcm_beam` (`tools/rainbow/king_adpcm_beam.c`, ~2.1 dB better SNR at
  rate 0 and ~9.9 dB better at rate 1 than greedy `king_adpcm_enc.c`). If the encoder
  binary is not built yet, the script still emits the resampled `.s16le` files and prints
  the exact compile + encode commands.

**Pack multiple SFX into one resident KRAM bank + C header:**
```sh
python3 tools/audio/chiptune_convert.py to-sfx-bank \
    assets/sfx/*.wav build/sfx_bank.bin build/sfx_bank.h \
    --rate 1 --normalize -1.0
```
The generated header contains `SFX_COUNT`, per-sound `start`/`end` word offsets, and a
`_Static_assert` guard.

---

## 3. Mixing & Quality Checks

- **Headroom:** normalize BGM to `-1.0 dBFS` (or `-3.0 dBFS` if loud SFX play over it)
  and SFX to `-1.0 dBFS` so summed output does not clip.
- **Zero-crossing / DC offset:** remove DC offset before ADPCM encoding (`ffmpeg`
  `highpass=f=20` or the tool's `--dc-remove` flag) — DC bias wastes ADPCM step range.
- **Channel balance:** PC-98 OPN/OPNA tracks sometimes hard-pan instruments; inspect
  left/right RMS independently. For mono SFX, use `--mono` to halve KRAM cost.
- **Playback verification:** always capture with `pcfx-headless --wav out.wav` and
  compare duration, pitch, clipping, and L/R RMS against the source WAV (`pcfx-audio §4`).
  Remember: emulator audio accuracy is necessary, **not** proof of retail hardware.

---

## Red-Flag Anti-Patterns

- **Encoding directly from 44.1 kHz to ADPCM without resampling to `31469` / `15734` Hz:**
  plays at the wrong pitch and tempo.
- **Assuming ADPCM encodes cleanly from heavily clipped or DC-biased masters:** causes
  crackling and step-size runaway.
- **Leaving a loop click:** always verify loop start/end at zero crossings or use
  `find-loop` on a 2+ loop capture.
- **Reading CD-DA tracks by binary number instead of BCD:** use libgamefx's
  `eris_cdda_music_*` or `examples/cdda-lowlevel` (`pcfx-audio §2`), not libpcfx's player.
- **Triggering CD reads from SFX/input paths:** rewinds active CD-DA music.

## Related

- `pcfx-audio` · `pcfx-kram-layout` · `pcfx-cd-assets` · `pcfx-emulator-testing`
