BUILD := build
NAME := tetsu_hires_480i
OBJECTS := $(BUILD)/main.o
ASSET_TARGETS := $(BUILD)/still.bin $(BUILD)/still_meta.h
APPEND := $(BUILD)/still.bin
LBA_DEFINE := BINARY_LBA_STILL_BIN
SOURCE_IMAGE ?= assets/source.png
DISC_TITLE := PCFX GAME EXAMPLE
PCFX_TOOLKIT_ROOT ?= $(abspath ../../../..)
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

$(BUILD)/still.bin $(BUILD)/still_meta.h &: tools/encode.py $(SOURCE_IMAGE) $(PCFX_TOOLKIT_ROOT)/PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py | $(BUILD)
	python3 tools/encode.py $(SOURCE_IMAGE) $(BUILD) --iterations 3

$(BUILD)/main.o: src/main.c $(BUILD)/still_meta.h $(LBA_HEADER) | $(BUILD)
