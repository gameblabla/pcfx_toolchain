PCFX_TOOLKIT_ROOT ?= $(firstword $(foreach d,. .. ../.. ../../.. ../../../..,$(if $(wildcard $(d)/scripts/pcfx-rules.mk),$(abspath $(d)))))
OUT := .
NAME := cube3d
FRAMES ?= 2400
ASSET_TARGETS := src/sin_table.h
PCFXEMU_PROF ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless-prof
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: bench prof hosttest
src/sin_table.h: tools/gen_sin.py
	python3 tools/gen_sin.py > $@

bench: cd
	F=$$($(NM) $(NAME).elf | awk '/ _g_fields$$/{print $$1}'); \
	R=$$($(NM) $(NAME).elf | awk '/ _g_rendered_frames$$/{print $$1}'); \
	$(PCFXEMU) --bios-dir $(BIOSDIR) --pcfx --frames $(FRAMES) \
	    --ram-csv bench.csv --ram-word 0x$$F --ram-word 0x$$R $(NAME).cue >/dev/null && \
	python3 tools/bench.py bench.csv

prof: cd
	$(PCFXEMU_PROF) --bios-dir $(BIOSDIR) --pcfx --frames $(FRAMES) \
	    $(NAME).cue 2>&1 | sed -n '/V810 PROFILE/,/^####################/p'

# No PC-FX headers: cube3d.c's HOST_TEST half is plain C99.
hosttest: src/sin_table.h
	cc -O2 -Wall -o hosttest hosttest.c
	./hosttest

clean::
	rm -f bench.csv src/sin_table.h hosttest cube_pair.ppm
