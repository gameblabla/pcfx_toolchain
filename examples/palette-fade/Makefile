# Static indexed KING picture faded by blanking-safe palette writes.
# Build rules: scripts/pcfx-rules.mk.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= game
OUT            := .
DISC           := bincat
CDLINK_TXT     := cdlink.txt
CDLINK         ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

src/fade_palette.h: tools/make_palette.py $(PCFX_TOOLKIT_ROOT)/PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py
	python3 tools/make_palette.py

build/main.o: src/fade_palette.h

clean::
	rm -f out.bin lbas.h
