NAME := bios_save_game
DISC_TITLE := PCFX GAME EXAMPLE
INCLUDES := -I../game-demo-common
PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

build/main.o: src/main.c ../game-demo-common/screen.h ../game-demo-common/wait_frame.h | build
