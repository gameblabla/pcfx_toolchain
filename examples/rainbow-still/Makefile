# RAINBOW still image with endless horizontal pan.
#   make cd                      encode the test card, build, link the disc
#   make cd IMAGE=my.png         any 256x240 PNG (FIT=stretch to resize)
#   make validate                emulator screenshots + RAINBOW gates

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
ROOT           := $(PCFX_TOOLKIT_ROOT)
NAME           ?= rainbow_still
IMAGE          ?= build/pattern.png
FIT            ?= strict
SCALE          ?= auto
# eris_cd_read_kram is hardware-confirmed for one arm of 16 KiB.
MAX_BYTES      ?= 16384
FRAMES         ?= 1200

# Disc products stay next to this Makefile; cdlink runs here, so the asset's LBA
# define is BINARY_LBA_BUILD_STILL_BIN. Build rules: scripts/pcfx-rules.mk.
OUT            := .
CDLINK_TXT     := build/cdlink.txt
APPEND         := build/still.bin
LBA_DEFINE     := BINARY_LBA_BUILD_STILL_BIN
ASSET_TARGETS  := build/still.bin build/rainbow_still.h
DISC_TITLE     := RAINBOW STILL
DISC_DATE      := 20260922
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: image validate FORCE

build/pattern.png: tools/make_pattern.py
	@mkdir -p build
	$(PYTHON) $< $@

# Re-encode when the image or any encode setting changes, not on every make.
ENCODE_ARGS    := $(IMAGE) $(FIT) $(SCALE) $(MAX_BYTES)
build/encode.args: FORCE
	@mkdir -p build
	@echo '$(ENCODE_ARGS)' | cmp -s - $@ || echo '$(ENCODE_ARGS)' > $@

build/rainbow_still.h: build/still.bin
build/still.bin: $(IMAGE) build/encode.args $(ROOT)/tools/rainbow/rainbow_codec.py
	$(PYTHON) $(ROOT)/tools/rainbow/rainbow.py image $(IMAGE) build/still.bin \
	  --fit $(FIT) --scale $(SCALE) --max-bytes $(MAX_BYTES) \
	  --header build/rainbow_still.h --preview build/still_host.png \
	  --report build/still.json

image: build/still.bin

validate: cd
	$(PYTHON) $(ROOT)/tools/rainbow/validate_still.py --cue $(NAME).cue \
	  --image $(IMAGE) --fit $(FIT) --out build/validate

