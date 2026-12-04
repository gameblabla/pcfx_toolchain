# PC-FX TETSU 1024-clock mixed-rate 480i still image experiment

This example builds a PC-FX homebrew CD with the supplied photograph as a **full
480-distinct-line interlaced image**. It is not a 1024x480 independently
addressable framebuffer, and the PNGs are idealized **predictions**, not a
PC-FX video capture.

## Video signal design

Based on the original 1995 Japanese NEC/Hudson chip documents, in the supplied
toolkit: `DOCUMENTATION/ORIGINAL_JPN/C6261.WRI` and
`DOCUMENTATION/ORIGINAL_JPN/C6272_2.WRI` / `C6272_3.WRI`. The English
translations of C6261 sections 2.2.3, 2.3.2, 2.3.3, 2.4.2, 2.6, 2.7 and 2.10
are especially useful.

- HuC6261/TETSU: **7.16 MHz** VDC clock, **21.48 MHz** composition clock.
- KING BG0: **256x480i**, direct 16M YUV 4:2:2, 240 unique rows per field;
  content stored in 256x512 KRAM BG0, field 0 at rows 0..239, field 1 at 256..495.
- Both HuC6270 VDCs: **320x480i** with two simultaneous 4bpp planes that
  form one expanded 8bpp index at TETSU. Reserved low-nibble zero = transparent.
  Each VDC has its own 64x64 BAT and two fields of 40x30 unique 8x8 tiles.
- VDC is drawn *in front of* KING. Transparent VDC pixels reveal KING. TETSU
  selects the visible source at 21.48 MHz in high-dotclock mode. A KING pixel
  lasts 4 mixer clocks; a VDC pixel lasts 3. Source boundaries can occasionally
  form a one-clock-wide feature. **1024 is the timing grid, not the number of
  independently programmable pixels.** The union of the KING and VDC grids
  has 495 distinct internal boundary locations across the idealized span
  (496 potential intervals), before layer/priority constraints and output
  analog filtering.
- TETSU field mode 2 is the default. It weaves odd field scanlines into even
  scanline gaps, preserving **480 independent input rows**. The fields are not
  interlaced by copying or blurring the same 240 lines.
- Press joypad **I** to toggle the VDC detail plane for A/B comparison.
  Press **II** to switch between normal and half-dot-shift interlace; the latter
  is a separate hardware mode and **is not validated by the software model**.

The effective apparent resolution must be measured on real video hardware.
You cannot resolve arbitrary 1024 black-white picture elements over S-Video;
S-Video, composite and analog YUV/component are all analog outputs. Component
requires an additional modification to the stock PC-FX.

## Build with original toolkit

Copy the `tetsu-hires-480i` directory into the toolkit's `examples/` directory,
then from `examples/tetsu-hires-480i/` run:

```sh
python3 -m pip install pillow numpy scipy
make clean && make cd
python3 tools/verify_assets.py build
```

Result: `build/tetsu_hires_480i.cue` and `build/tetsu_hires_480i.bin`.
The former is the CD cue sheet; **the two files must remain together**.
You can replace `assets/source.png` with another photo and rebuild.
The script's default `stretch` maps the original wide image into the full
480-line raster (anamorphic source proportions) instead of wasting scanlines
on letterboxing. Use `--fit crop` or `--fit contain` manually for other framing.

The encoder optimizes the 1024-clock digital mix by iterating between the
16M KING background (8-bit Y, shared U/V per two pixels) and a quantized
240-color VDC foreground (plus transparency). It prioritizes independent
vertical rows and does **not** exchange 480i vertical detail for staggered
half-dot sampling. This exact image yielded ~29% lower idealized RGB MSE
than KING alone. The score is not measured horizontal resolution.

## Emulator patch

`../../patches/pcfxemu-huc6261-1024.patch` is applied from the **toolkit
root**, assuming the unmodified source from the supplied archive:

```sh
patch -p1 < pcfx_hires/patches/pcfxemu-huc6261-1024.patch
cd vendor/pcfxemu
make -f Makefile.headless CHD=NO -j4
```

The patch expands the headless framebuffer to 1024x480, selects the 1024-clock
output by default, and in the 1024 mode uses **sample-and-hold** (`KING=x/4`,
`VDC=x/3`) instead of smoothing KING pixels before composition. These are
software signal-model changes; they don't change the console's registers or
permit arbitrary 1024-wide image data. The exact left-edge phase, chip DAC
bandwidth and half-dot-shift 7 MHz behavior are **not completely specified**
by the documents and still need oscilloscope/capture calibration. The software
encoder currently assumes a VDC active starting coordinate of 32 master ticks
within the 1024-tick image interval; compare a vertical edge calibration
pattern against the real output and adjust `VDC_ORIGIN` in `tools/encode.py`
if the picture shows horizontal misregistration.

## Testing status / limitations

- **Completed:** V810 code compiles and links; `pcfx-cdlink-large` produces
  a bootable-format cue/bin; the image-data verifier validates all three
  binary streams, the two separate 240-row fields, bitplane index restrictions
  and KRAM/VRAM footprints; modified headless emulator compiles.
- **Not completed:** end-to-end boot/screenshot validation because the legally
  required PC-FX BIOS was **not supplied** and is not in this environment.
  `pcfx-headless` refuses to load a disc without it. Please provide a BIOS
  locally via `--bios-dir` and run at least 1800 fields for first boot.
- **Not verified on silicon:** field-page switching on the exact raster,
  phase of VDC relative to KING, KING direct-16M CG bank-B behavior with
  512-high screens, full KRAM/CD DMA contention, visual stability of high-
  frequency test pixels and any output bandwidth beyond normal 7MHz raster.
- **Known model limitation:** this emulator still does not implement the
  documented mode-3 half-dot shift. It is optional and off by default.

Actual full bandwidth is limited by the PC-FX analog outputs and CRT/capture
response. In particular, a *one-master-clock* pulse may be heavily attenuated;
there is no credible claim of 1024 independent horizontal image samples.
