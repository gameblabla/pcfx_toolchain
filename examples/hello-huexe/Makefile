# The same bring-up program emitted as a HuEXE001 PC-FXGA executable.
# Build rules: scripts/pcfx-rules.mk.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
NAME           ?= hello_huexe
OUT            := .
DISC           := none
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

all: huexe

run: huexe
	$(PCFXEMU) $(if $(BIOSDIR),--bios-dir "$(BIOSDIR)") --pcfxga \
		--auto-run --frames $(FRAMES) --screenshot $(NAME).png $(CURDIR)/$(NAME).ex
