# Large-game CD asset example. The boot binary is kept separate from an external
# append file so the asset does not consume the BIOS-loaded RAM image.
# Build rules: scripts/pcfx-rules.mk; the disc step is this example's own.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= large_assets
PROGRAM        := build/$(NAME)_boot.bin
DISC           := none
DISC_CUE       := build/$(NAME)_disc.cue
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

CD_PREFIX      := build/$(NAME)_disc
ASSET          := assets/large_blob.dat

.PHONY: asset inspect

asset: $(ASSET)

$(ASSET):
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/pcfx_large_game.py make-fixture $@ --bytes 393216

$(CDLINK_TXT): $(PROGRAM) $(ASSET) | $(BUILD)
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/pcfx_large_game.py write-cdlink \
		--boot $(PROGRAM) --asset $(ASSET) --output $@ \
		--lba-header $(LBA_HEADER) --name "PC-FX Large Asset Example"

$(CD_PREFIX).bin $(CD_PREFIX).cue: $(CDLINK_TXT)
	$(call pcfx_need_tool,$(CDLINK))
	$(CDLINK) $(CDLINK_TXT) $(CD_PREFIX)
	# The CUE sits next to the BIN; make its FILE entry relative to the CUE.
	sed -i 's|^FILE "$(dir $(CD_PREFIX))|FILE "|' $(CD_PREFIX).cue

cd: $(CD_PREFIX).cue

inspect: $(LBA_HEADER)
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/pcfx_large_game.py inspect-lbas $(LBA_HEADER)

clean::
	rm -f assets/large_blob.dat
