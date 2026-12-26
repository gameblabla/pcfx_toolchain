# Provenance of `tools/rainbow`

Host-only PC-FX RAINBOW (HuC6271) authoring tools. Everything here runs on the
build machine; nothing runs on the V810.

## What each file is

| File | Role |
|---|---|
| `rainbow_codec.py` | MPCONV-compatible HuC6271 still-image encoder (base tables, integer FDCT, null runs, rescale controls, stuffed sizes, word alignment, inner dummy + guard). |
| `rainbow_decode.py` | Strict entropy validator + approximate host preview. Follows `pcfxemu`'s decoder for Huffman/zigzag/null/rescale semantics; the floating IDCT and chroma upsampling are approximations. |
| `rainbow.py` | CLI: `image`, `video`, `inspect`, `repair-legacy`. Imports the two modules above plus `pcfv`. |
| `pcfv.py` | `PCFV0001` sector container (video frames + interleaved MP2) shared by authoring, repair, and inspection. |
| `test_rainbow.py` | Host regression tests: byte-identical to Doom's encoder, strict framing, legacy rejection + lossless repair, null runs, container limits. |
| `validate_still.py` | Emulator gate for a still/pan disc: pan shift, whole-picture error, worst-macroblock error (strip starvation). Used by `examples/rainbow-still`. |
| `rainbow_movie.py` | Any ffmpeg input -> `RMV2` movie for `examples/rainbow-movie`: 256x448 interlaced (centered in 256x480, 14 strips/field), 29.97 Hz field pairs with adaptive holds, per-chunk rate control, Mode 2 Form 2 (2324 B, default) or Mode 1 (2048 B), beam-search KING ADPCM stereo (`--land`). Derived from Time Gal PC-FX's `encode.py`. |
| `field.c` | Native C host encoder for 14-strip RAINBOW fields: DCT, DC/AC trellis, NULL runs for black tiles, block-edge refinement, and coherent odd-field error. Copied from Time Gal PC-FX. |
| `king_adpcm_enc.c` | Greedy KING 4-bit ADPCM encoder (the decoder as measured on a console, 2026-12-26). At rate code 0 byte-identical to FE_game's `pcfx/tools/adpcm_enc.c`; at 1..3 no longer, as that one loses the low bits of each step. Installed as `toolchain/bin/king-adpcm-enc`. |
| `king_adpcm_beam.c` | Beam-search KING 4-bit ADPCM encoder with `--land` (lands decoder cleanly in reset state `(0, 0)` for seamless movie chaining; ~2.1 dB higher SNR at rate 0, ~9.9 dB at rate 1 than greedy). From Time Gal PC-FX's `adpcm.c`; rate codes 1..3 after the console's decoder since 2026-12-26. |
| `checks.py` | Computes 32-bit prefix-sum-of-prefix-sums checksums per 8-sector DMA group, appended to the RMV2 header stored in boot-program RAM so damaged Form 2 sectors are detected and repaired before display. Copied from Time Gal PC-FX. |
| `f2track.py` | Appends the movie track as raw 2352-byte MODE2/2352 XA Form 2 (2324 B payload, EDC) or MODE1/2352 (2048 B payload, EDC + P/Q parity) sectors, writing `MOVIE_COPIES=2` copies by default for recovery. Copied from Time Gal PC-FX. |
| `validate_movie.py` | Emulator gate for an RMV2 movie disc: all 21 `g_rainbow_stats` counters from a RAM log (through the linker map), both voices' sound, a mid-movie screenshot (448 active lines centered in 480) against the host decode. |

`rainbow_codec.py` produces byte-identical streams to Doom PC-FX's
`gen_pcfx_rainbow_bg.py` (checked by `test_rainbow.py` at scales 0, 5 and 15; verified
2026-09-22 on four images x four scales). It was derived from that script
(`tools/large-game/doom/`, mirrored at `vendor/doompcfx/tools/`), which in turn
was reverse-engineered from `MPCONV2.EXE` (base tables at data offsets
`0x0902`/`0x0942`, integer FDCT, `0x10..0x1F` scale controls, null runs) and
checked against the HuC6272 manual (`DOCUMENTATION/ORIGINAL_JPN/C6272_2.WRI`,
§3.4.2: three `0000H` guard words per 16-raster block; scrolling/split
playback) and `MPCONV2.HLP` (scale 0 finest … 15 coarsest, word alignment +
separate dummy region).

`rainbow_decode.py` transcribes `vendor/pcfxemu/mednafen/pcfx/rainbow_fast.c`
(Huffman LUTs, zigzag, null-run fill, qtable rescale, EOB handling) with a
stricter physical-framing check than the emulator needs: it rejects truncated
entropy, unstuffed `FF`, bad sizes, and missing guard words. Like the chip (and
pcfxemu ≥ 04fec17), it decodes the two inner-dummy bytes as entropy; only the
trailing-rescale drain and the alignment check stay out of them, so retail streams
whose last code ends in the dummy are accepted. `rainbow_codec.py` still writes and
checks a zero dummy for its own output. It is a
gate for catching bad encodes on the host, not a third emulator backend.

## What these tools do NOT prove

- The host preview is **not pixel-exact**: neither emulator backend nor retail
  silicon is modelled exactly (integer IDCT rounding, chroma interpolation).
- A passing `inspect` does **not** prove the 16-raster transfer deadline is met
  under the real workload, or that timing is hardware-correct. Confirm motion,
  scrolling, and sound on `pcfx-headless` captures and, for release claims, on
  real hardware (see `pcfx-emulator-testing` §7).
- `repair-legacy` preserves entropy bits; it cannot repair coefficients that
  were quantized with the wrong tables or arithmetic. Re-encode from source
  when quality is the problem.
