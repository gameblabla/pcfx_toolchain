# `examples/pc98-common`

Header-only, freestanding C helpers shared by PC-98 -> PC-FX port projects:

- `pcfx_mixed_480i.h` — verified 7 MHz mixed-grid 480i setup (KING BG0 256-wide +
  dual 7 MHz VDCs with `VDB7=0x8000` 256-color nibble expansion, height-before-width
  `king_set_bg_size`, unique Tetsu priorities, double-read-safe `pcfx_stable_raster()`,
  and correct 8bpp KRAM byte-lane writer).
- `pcfx_cd_pak.h` — chunked `eris_cd_read_dma` bounce streamer for sector-aligned
  `APPEND` asset packs.
- `pcfx_platform.h` — clean PC-98 -> PC-FX seam for input polling, field waiting,
  blanking-safe palette loading, audio hooks, and optional RAINBOW video slots.

Add to any project `Makefile` before including `scripts/pcfx-rules.mk`:

```makefile
INCLUDES += -I$(PCFX_TOOLKIT_ROOT)/examples/pc98-common
```
