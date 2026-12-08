# PC-FX project template Makefile (self-contained; does not use example.mk).
#
#   export PCFX_TOOLKIT_ROOT=..       # toolkit root, relative to this project
#   make            -> game.elf / game.program.bin
#   make cd         -> game.cue + game.bin (bootable disc image)
#   make run        -> build the disc and screenshot it in the emulator
#   make clean
#
# PCFX_TOOLKIT_ROOT points at this bundle. The automatic candidates cover a project
# copied under the toolkit root and the original template location; override it for
# a project copied elsewhere. The compiler is the V810 LLVM (clang + ld.lld,
# target v810-unknown-pcfx) from $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk;
# override V810_LLVM / V810_SYSROOT there to use another install.

PCFX_TOOLKIT_ROOT ?= $(or $(foreach d,. .. ../.. ../../..,$(if $(wildcard $(d)/vendor/libgamefx/ldscripts/v810.x),$(d))),.)
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk
PCFXEMU       ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-headless
BINCAT        ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/bincat
CDLINK        ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink
BIOSDIR       ?= $(PCFX_BIOS_DIR)

NAME           = game
OBJECTS        = src/main.o

# PCFX_CFLAGS: libgamefx + newlib headers and gp-relative small data for
# objects up to 256 bytes (-mllvm -v810-sda-threshold=256, the clang
# equivalent of v810-gcc -msda=256).
CFLAGS         = $(PCFX_CFLAGS) -O2 -Wall -std=gnu99 $(EXTRA)
LDFLAGS        = $(PCFX_LDFLAGS)
LIBS           = $(PCFX_LIBS)

.PHONY: all cd run clean

all: $(NAME).program.bin

%.o: %.c
	$(CC) $(CFLAGS) $< -c -o $@
%.o: %.S
	$(AS) $(ASFLAGS) $< -o $@

$(NAME).elf: $(OBJECTS)
	$(LD) $(LDFLAGS) $(OBJECTS) $(LIBS) -o $@ -Map $(NAME).map

$(NAME).program.bin: $(NAME).elf
	$(OBJCOPY) -O binary $< $@

# bincat concatenates the program (+ any extra data files) into out.bin and
# emits lbas.h with each file's disc LBA. pcfx-cdlink then wraps out.bin in a
# bootable PC-FX disc described by cdlink.txt.
cd: $(NAME).program.bin
	$(BINCAT) out.bin lbas.h $(NAME).program.bin $(ADD_FILES)
	$(CDLINK) cdlink.txt $(NAME)

# ~1200 frames of BIOS boot animation before your code draws anything.
run: cd
	$(PCFXEMU) --bios-dir $(BIOSDIR) --pcfx --frames 1800 \
	    --screenshot shot.png $(NAME).cue

clean:
	rm -f $(OBJECTS) $(NAME).elf $(NAME).program.bin $(NAME).bin $(NAME).map \
	      out.bin lbas.h $(NAME).cue shot.png
