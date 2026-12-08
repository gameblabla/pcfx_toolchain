NAME := vdc_scroll_map
OBJECTS := build/main.o build/map_data.o
ASSET_TARGETS := build/map_patterns.bin build/map_cells.bin build/map_meta.h
DISC_TITLE := PCFX GAME EXAMPLE
INCLUDES := -I../game-demo-common
PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

build/map_patterns.bin build/map_cells.bin build/map_meta.h &: tools/pack_map.py ../../map_test/scene1_section_1_map.png $(PCFX_TOOLKIT_ROOT)/PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py
	python3 tools/pack_map.py ../../map_test/scene1_section_1_map.png build/map_patterns.bin build/map_cells.bin build/map_meta.h

build/main.o: ../game-demo-common/wait_frame.h build/map_meta.h
build/map_data.o: build/map_patterns.bin build/map_cells.bin src/map_data.S | build
