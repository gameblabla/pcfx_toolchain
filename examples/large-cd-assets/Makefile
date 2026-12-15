# Large-game CD asset example. The boot binary is kept separate from an external
# append file so the asset does not consume the BIOS-loaded RAM image.
# Build rules: scripts/pcfx-rules.mk.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= large_assets
PROGRAM        := build/$(NAME)_boot.bin
DISC_NAME      := $(NAME)_disc
ASSET          := build/large_blob.dat
APPEND         := $(ASSET)
DISC_TITLE     := PC-FX Large Asset Example
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: asset inspect

asset: $(ASSET)

$(ASSET): | $(BUILD)
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/pcfx_large_game.py make-fixture $@ --bytes 393216

inspect: cd
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/pcfx_large_game.py inspect-lbas $(LBA_HEADER)
