# Static RAINBOW image viewer. Fit the source offline, encode it, append it
# to the disc, and load the stream into KRAM during startup.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
ROOT           := $(PCFX_TOOLKIT_ROOT)
NAME           ?= image_cd_viewer
IMAGE          ?= assets/source.png
FIT            ?= contain
SCALE          ?= auto
# eris_cd_read_kram is hardware-confirmed for one arm of 16 KiB.
MAX_BYTES      ?= 16384

# Disc products stay next to this Makefile; cdlink runs here, so the asset's LBA
# define is BINARY_LBA_BUILD_STILL_BIN. Build rules: scripts/pcfx-rules.mk.
OUT            := .
CDLINK_TXT     := build/cdlink.txt
APPEND         := build/still.bin
LBA_DEFINE     := BINARY_LBA_BUILD_STILL_BIN
ASSET_TARGETS  := build/still.bin build/rainbow_still.h
DISC_TITLE     := IMAGE CD VIEWER
DISC_DATE      := 20260923
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: image validate FORCE

# Re-encode when the image or any encode setting changes, not on every make.
ENCODE_ARGS    := $(IMAGE) $(FIT) $(SCALE) $(MAX_BYTES)
build/encode.args: FORCE
	@mkdir -p build
	@echo '$(ENCODE_ARGS)' | cmp -s - $@ || echo '$(ENCODE_ARGS)' > $@

build/fitted.png: $(IMAGE) build/encode.args tools/prepare_image.py
	$(PYTHON) tools/prepare_image.py $(IMAGE) $@ --fit $(FIT)

build/rainbow_still.h: build/still.bin
build/still.bin: build/fitted.png build/encode.args \
		$(ROOT)/tools/rainbow/rainbow.py \
		$(ROOT)/tools/rainbow/rainbow_codec.py \
		$(ROOT)/tools/rainbow/rainbow_decode.py \
		$(ROOT)/tools/rainbow/pcfv.py
	$(PYTHON) $(ROOT)/tools/rainbow/rainbow.py image build/fitted.png build/still.bin \
	  --fit strict --scale $(SCALE) --max-bytes $(MAX_BYTES) \
	  --header build/rainbow_still.h --preview build/still_host.png \
	  --report build/still.json

image: build/still.bin

validate: cd
	$(PYTHON) $(ROOT)/tools/rainbow/validate_still.py --cue $(NAME).cue \
	  --image build/still_host.png --fit strict --frames 1800,1860 --pan 0 \
	  --out build/validate

