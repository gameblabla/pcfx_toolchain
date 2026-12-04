BUILD := build
NAME := tetsu_hires_480i
OBJECTS := $(BUILD)/main.o
ASSET_TARGETS := $(BUILD)/still.bin $(BUILD)/still_meta.h
APPEND := $(BUILD)/still.bin
LBA_DEFINE := BINARY_LBA_STILL_BIN
SOURCE_IMAGE ?= assets/source.png
include ../game-example.mk

$(BUILD)/still.bin $(BUILD)/still_meta.h &: tools/encode.py $(SOURCE_IMAGE) | $(BUILD)
	python3 tools/encode.py $(SOURCE_IMAGE) $(BUILD) --iterations 3

$(BUILD)/main.o: src/main.c $(BUILD)/still_meta.h $(LBA_HEADER) | $(BUILD)
	$(CC) $(CFLAGS) -I$(BUILD) -c $< -o $@
