# Static indexed KING picture faded by blanking-safe palette writes.
# Build rules: scripts/pcfx-rules.mk.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= game
OUT            := .
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

src/fade_palette.h: tools/make_palette.py $(PCFX_TOOLKIT_ROOT)/PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py $(COLORS_STAMP)
	python3 tools/make_palette.py

build/main.o: src/fade_palette.h
