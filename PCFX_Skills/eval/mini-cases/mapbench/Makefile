# mapbench: FE_game's tactics map renderer alone (src/maprend.c, 256-colour build maprend8.c, asm span mr_span8.S), timed on the PC-FX.
#   make cd          build the disc (mapbench.cue)
#   make fx-check    run it headless: fields for 48 pictures (lower is better) and the pictures' checksum (must stay the same)
#   make fx-bless    accept the current result as the baseline
PCFX_TOOLKIT_ROOT ?= $(HOME)/Documents/DEV/pcfx_toolchain
NAME       := mapbench
OUT        := .
DISC       := bincat
CDLINK_TXT := cdlink.txt
CDLINK     ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink
ICACHE     ?= 1
ICACHE_AT  := 1200
ICACHE_FIELDS := 200
EXTRA      := -DPFXR_ASM
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

# make prof: per-function cycles of the run (fields ~1150..1780 hold the drawing)
SYMS ?= $(PCFX_TOOLKIT_ROOT)/vendor/doompcfx/tools/v810_prof_symbols.py
prof: cd
	@$(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless --pcfx --frames 1200 --state-out build/prof.state mapbench.cue >/dev/null 2>&1
	@V810_PROF_OUT=build/prof.csv $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless-prof --pcfx --frames 450 --state-in build/prof.state mapbench.cue > build/prof.log 2>&1
	@sed -n '/V810 PROFILE/,/opcodes by cycles/p' build/prof.log | head -20
	@python3 -I $(SYMS) build/prof.csv --elf mapbench.elf --top 20
