# Minimal verified PC-FX bring-up example: KING BG0 bitmap, the disc made with
# bincat and the hand-written cdlink.txt. Build rules: scripts/pcfx-rules.mk.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= game
OUT            := .
DISC           := bincat
CDLINK_TXT     := cdlink.txt
CDLINK         ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

clean::
	rm -f out.bin lbas.h
