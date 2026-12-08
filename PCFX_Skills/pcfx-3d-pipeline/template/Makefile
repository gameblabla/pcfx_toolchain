# cube3d - rotating flat-shaded cube, software 3D on PC-FX, drawn the FE_game
# way: 16bpp KING BG0, RAM work frame, row-extent uploads, 480i field-aware
# matched pairs or 240p progressive (button I; PCFX_Skills/pcfx-3d-pipeline).
#
#   export PCFX_TOOLKIT_ROOT=..       # toolkit root, relative to this project
#   make            -> cube3d.program.bin
#   make cd         -> bootable disc (cube3d.cue)
#   make run        -> build the disc and screenshot it (2400 frames: an even
#                      count, see the skill on 480i screenshots)
#   make bench      -> pictures per field from the program's own counters
#   make prof       -> build with profiling and dump the V810 profile
#   make hosttest   -> the host oracle: faces vs geometry, raster vs point-in-quad
#   make EXTRA=-DCUBE_PROGRESSIVE cd   start in 240p
#   make clean
#
# PCFX_TOOLKIT_ROOT points at this bundle. The automatic candidates cover a project
# copied under the toolkit root and the original template location; override it for
# a project copied elsewhere. The compiler is the V810 LLVM (clang + ld.lld,
# target v810-unknown-pcfx) from $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk.

PCFX_TOOLKIT_ROOT ?= $(or $(foreach d,. .. ../.. ../../..,$(if $(wildcard $(d)/vendor/libgamefx/ldscripts/v810.x),$(d))),.)
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk
PCFXEMU       ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless
PCFXEMU_PROF  ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless-prof
BINCAT        ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/bincat
CDLINK        ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink
BIOSDIR       ?= $(PCFX_BIOS_DIR)
FRAMES        ?= 2400

NAME           = cube3d
OBJECTS        = src/cube3d.o

CFLAGS         = $(PCFX_CFLAGS) -O2 -Wall -std=gnu99 $(EXTRA)
LDFLAGS        = $(PCFX_LDFLAGS)
LIBS           = $(PCFX_LIBS)

.PHONY: all cd run bench prof hosttest clean

all: $(NAME).program.bin

src/sin_table.h: tools/gen_sin.py
	python3 tools/gen_sin.py > $@

%.o: %.c src/sin_table.h
	$(CC) $(CFLAGS) $< -c -o $@
%.o: %.S
	$(AS) $(ASFLAGS) $< -o $@

$(NAME).elf: $(OBJECTS)
	$(LD) $(LDFLAGS) $(OBJECTS) $(LIBS) -o $@ -Map $(NAME).map

$(NAME).program.bin: $(NAME).elf
	$(OBJCOPY) -O binary $< $@

cd: $(NAME).program.bin
	$(BINCAT) out.bin lbas.h $(NAME).program.bin
	$(CDLINK) cdlink.txt $(NAME)

run: cd
	$(PCFXEMU) --bios-dir $(BIOSDIR) --pcfx --frames $(FRAMES) \
	    --screenshot shot.png $(NAME).cue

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

clean:
	rm -f $(OBJECTS) $(NAME).elf $(NAME).program.bin $(NAME).bin $(NAME).map \
	      out.bin lbas.h $(NAME).cue shot.png bench.csv src/sin_table.h \
	      hosttest cube_pair.ppm
