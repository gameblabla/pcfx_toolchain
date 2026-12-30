# Common build rules for PC-FX programs (every example uses them).
#
#   NAME := mygame                  # set what you need, then:
#   include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk
#
# What it does: compiles src/*.c and src/*.S into $(BUILD), links with ld.lld through a
# per-program linker script ($(BUILD)/$(NAME).x: libgamefx's v810.x with the trained
# instruction-cache layout INCLUDEd into .text when $(ICACHE_LAYOUT) exists), makes the
# raw program, a disc, a HuEXE, and trains the layout (`make icache`).
#
# Variables (all optional; set them before the include):
#   NAME            program name                                  (game)
#   BUILD           objects and generated files                   (build)
#   OUT             elf, map, program, disc, screenshot           ($(BUILD))
#   SRCS            sources                                       (src/*.c src/*.S)
#   OBJECTS         objects                                       (from SRCS: $(BUILD)/%.o)
#   INCLUDES        extra -I flags; OPT optimisation flags (-O2); EXTRA extra CFLAGS
#   ASSET_TARGETS   generated files every object waits for
#   DISC            cdlink (default): $(BUILD)/cdlink.txt is generated, APPEND files are
#                   appended, and the program is relinked until $(LBA_HEADER) settles;
#                   none: no disc rule (HuEXE only, or the Makefile writes its own `cd`)
#   MODE1           1 for MODE1/2048, default 0 for MODE1/2352
#   ILLEGAL_COLORS  0 (default): the converters only make colours whose red, green and blue are in 0..255;
#                   1: also those a CRT smears, for LCDs and upscalers (warns; assets are made again)
#   APPEND          files appended to the disc (paths as built)
#   LBA_DEFINE      placeholder define for the first link before the LBAs are known
#   DISC_TITLE, DISC_DATE   header fields of the generated cdlink.txt
#   TRACK1_WAV      an audio track 1 in front of the data track, as on retail discs (the
#                   spoken "this is a PC-FX disc" warning); the data track becomes track 2 with
#                   its 2 s pre-gap, and lbas.h counts both (pcfx-cdlink `track1audio`)
#   CDDA_DIR        CD-DA tracks after the data track, one per WAV (pcfx-cdlink `cddadir`)
#   CDDA_HEADER     optional generated track macros (provide a stub for the first compile)
#   MASTER_DIR      `make master` output: the disc laid out for pressing   ($(OUT)/master)
#   DDP_DIR         `make ddp` output: a DDP 2.00 fileset of it             ($(OUT)/ddp)
#   OPENDDP         openddp executable for `make ddp` (toolchain/bin/openddp)
#   CDLINK_TXT      the cdlink manifest; paths in it are relative to $(OUT) ($(BUILD)/cdlink.txt)
#   FRAMES          emulator fields for `make run` (1800)
#   ICACHE          1 (default): link with $(ICACHE_LAYOUT) when it exists, build with
#                   -ffunction-sections so every function is a placeable unit; 0: plain v810.x
#   ICACHE_LAYOUT   trained fragment                              (icache.ld)
#   ICACHE_AT       trace start fields for `make icache`, after the
#                   program is running (the BIOS boot takes ~1700)   (2000)
#   ICACHE_FIELDS, ICACHE_SECONDS, ICACHE_ARGS (extra layout.py args, e.g. --validate)
#   KTRACE_AT       first field of the `make ktrace` cycle trace      (2000)
#   KTRACE_FIELDS   fields traced (~2.7 MB each)                    (4)
#   KTRACE_ARGS     extra emulator arguments for the trace, e.g. --pad SELECT
#   KWAIT_ARGS      v810sim.py options for `make kwait`, e.g. --annotate myloop --try-uncached 4
#   KWAIT_SIM       v810sim.c what-if options, e.g. --latch 16, --uncached 8000-8400, --no-flag all
#   PCFX_HEADLESS_PROF  profiler emulator with V810_KTRACE_OUT (pcfxemu 317f2c6+; default toolchain/bin)
#   PCFX_LOOP_IDIOM 1: let clang turn loops into memset/memcpy calls (off by default)
#   FX_CATALOG      scene catalog for the check loop (fx.txt); FX_SEL scenes (all)
#
# Targets: all (default: cd, or the program with DISC=none), boot, cd, huexe, run,
#   master (tools/disc/pcfx_master.py: Red/Yellow Book gaps, raw Mode 1, checked), ddp (+ DDP),
#   disc-check (report what master would change),
#   icache (trace the disc and write $(ICACHE_LAYOUT)), icache-eval,
#   ktrace (cycle trace of the disc), kwait (replay it: KING write stalls, fetch, flag stalls, what-ifs), clean,
#   fx-check / fx-bless / fx-list / fx-look SCENE=name / fx-anim SCENE=name: the headless
#   check loop (scripts/pcfx-fx.py; scenes in $(FX_CATALOG); any video mode incl. 480i, 1024x480).

PCFX_TOOLKIT_ROOT ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
ifndef V810_TARGET
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk
endif
ROOT            ?= $(PCFX_TOOLKIT_ROOT)

NAME            ?= game
BUILD           ?= build
OUT             ?= $(BUILD)
SRCS            ?= $(wildcard src/*.c src/*.S)
OBJECTS         ?= $(patsubst src/%,$(BUILD)/%,$(patsubst %.S,%.o,$(SRCS:.c=.o)))
OPT             ?= -O2
ASSET_TARGETS   ?=
# PCFX_ILLEGAL_COLORS reaches every converter that uses PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py.
ILLEGAL_COLORS  ?= $(or $(PCFX_ILLEGAL_COLORS),0)
ifneq ($(filter-out 0 1,$(ILLEGAL_COLORS)),)
$(error ILLEGAL_COLORS must be 0 or 1)
endif
export PCFX_ILLEGAL_COLORS := $(ILLEGAL_COLORS)
ifeq ($(ILLEGAL_COLORS)$(MAKELEVEL),10)
$(warning ILLEGAL_COLORS=1: colours outside 0..255 are allowed. For LCDs and upscalers only, CRTs smear them)
endif
COLORS_STAMP    := $(BUILD)/colors.mode
DISC            ?= cdlink
APPEND          ?=
LBA_HEADER      ?= $(BUILD)/lbas.h
LBA_DEFINE      ?= BINARY_LBA_NONE_BIN
DISC_TITLE      ?= PCFX HOMEBREW
DISC_DATE       ?= 20260923
FRAMES          ?= 1800
PYTHON          ?= python3
CDLINK          ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/pcfx-cdlink-large
PCFXEMU         ?= $(PCFX_TOOLKIT_ROOT)/scripts/run-headless.sh
BIOSDIR         ?= $(PCFX_BIOS_DIR)

ICACHE          ?= 1
ICACHE_LAYOUT   ?= icache.ld
ICACHE_AT       ?= 2000
ICACHE_FIELDS   ?= 40
ICACHE_SECONDS  ?= 90
ICACHE_ARGS     ?=

ELF             ?= $(OUT)/$(NAME).elf
MAP             ?= $(OUT)/$(NAME).map
PROGRAM         ?= $(OUT)/$(NAME).program.bin
DISC_CUE        ?= $(OUT)/$(DISC_NAME).cue
HUEXE           ?= $(OUT)/$(NAME).ex
CDLINK_TXT      ?= $(BUILD)/cdlink.txt
DISC_NAME       ?= $(NAME)
MODE1           ?= 0
SECTOR_SIZE     ?= $(if $(filter 1,$(MODE1)),2048,2352)
# A command `cd` runs after finish_cd.py, e.g. to append a project's own track to $(DISC_CUE):
# every target that relinks the disc (all, cd, run, icache, master, ...) then gets the full cue.
CD_FINISH       ?=
PCFX_WARNING     = $(or $(TRACK1_WAV),$(PCFX_TOOLKIT_ROOT)/tools/disc/warning.wav)
CDDA_DIR        ?= $(PCFX_TOOLKIT_ROOT)/tools/disc/music
OPENDDP         ?= $(PCFX_TOOLKIT_ROOT)/toolchain/bin/openddp
LDSCRIPT        := $(BUILD)/$(NAME).x

ifeq ($(ICACHE),1)
PCFX_SECTION_FLAGS := -ffunction-sections
endif
# LLVM's loop-idiom pass turns plain store/copy loops into memset/memcpy calls, and libgamefx's memset
# is bytewise: a renderer's row clear became ~12% of its time. Off by default (as FE_game's build);
# PCFX_LOOP_IDIOM=1 keeps it.
ifeq ($(PCFX_LOOP_IDIOM),1)
PCFX_IDIOM_FLAGS :=
else
PCFX_IDIOM_FLAGS := -mllvm -disable-loop-idiom-memset -mllvm -disable-loop-idiom-memcpy
endif
CFLAGS          := $(PCFX_CFLAGS) -I$(BUILD) $(INCLUDES) $(OPT) $(PCFX_IDIOM_FLAGS) -Wall -std=gnu99 \
                   $(PCFX_SECTION_FLAGS) $(EXTRA)
ASFLAGS         := -I. -I$(BUILD) $(INCLUDES)
LDFLAGS         := -T$(LDSCRIPT) -L$(LIBGAMEFX_BUILD) -L$(V810_SYSROOT)/lib $(PCFX_CRT0)
LIBS            := $(PCFX_LIBS)

# a path as seen from $(OUT), where cdlink runs
pcfx_from_out    = $(if $(filter .,$(OUT)),$1,$(patsubst $(OUT)/%,%,$1))

.PHONY: all assets boot cd huexe run icache icache-eval clean pcfx-force fx-check fx-bless fx-list fx-look fx-anim
ifeq ($(DISC),none)
all: boot
else
all: cd
endif
assets: $(ASSET_TARGETS)
# Replaced only when ILLEGAL_COLORS changes: generated colours depend on it.
$(COLORS_STAMP): pcfx-force | $(BUILD)
	@echo $(ILLEGAL_COLORS) | cmp -s - $@ || echo $(ILLEGAL_COLORS) > $@
ifneq ($(strip $(ASSET_TARGETS)),)
$(ASSET_TARGETS): $(COLORS_STAMP)
endif
boot: $(PROGRAM)
huexe: $(HUEXE)

$(sort $(BUILD) $(OUT)):
	mkdir -p $@

# -MMD -MP: every object also depends on the headers and files it #includes (a struct change in a
# header, or a .c included by another .c, rebuilds every object that sees it; without this, objects
# with two layouts of one struct link together and the program misbehaves with no error).
$(BUILD)/%.o: src/%.c $(if $(filter cdlink,$(DISC)),$(LBA_HEADER)) $(ASSET_TARGETS) | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.S $(ASSET_TARGETS) | $(BUILD)
	$(AS) $(ASFLAGS) $< -o $@

-include $(OBJECTS:.o=.d)

# The linker script: v810.x with the layout fragment INCLUDEd before the catch-all *(.text).
# Remade every time but replaced only when it changes (the layout may also be deleted). The
# fragment is copied into $(BUILD) so a layout trained against libpcfx still names libgamefx.
$(LDSCRIPT): $(PCFX_LDSCRIPT) pcfx-force | $(BUILD)
	@if [ "$(ICACHE)" = 1 ] && [ -f "$(ICACHE_LAYOUT)" ]; then \
	  sed 's/libpcfx\.a:/libgamefx.a:/' "$(ICACHE_LAYOUT)" > $(BUILD)/icache.ld.new; \
	  cmp -s $(BUILD)/icache.ld.new $(BUILD)/icache.ld || cp $(BUILD)/icache.ld.new $(BUILD)/icache.ld; \
	  sed 's|^\([ \t]*\)\*(\.text)$$|\1INCLUDE $(abspath $(BUILD))/icache.ld\n\1*(.text)|' $< > $@.new; \
	else cp $< $@.new; fi
	@cmp -s $@.new $@ || cp $@.new $@
	@rm -f $@.new $(BUILD)/icache.ld.new
pcfx-force:

$(ELF): $(OBJECTS) $(LDSCRIPT) | $(OUT)
	$(LD) $(LDFLAGS) $(OBJECTS) $(LIBS) -o $@ -Map $(MAP)
	@# ld.lld is silent when a layout pattern matches nothing (e.g. a GCC-era layout naming
	@# .text.foo where clang emits .text._foo): warn so a dead layout is not mistaken for a live one.
	@if [ "$(ICACHE)" = 1 ] && [ -f "$(BUILD)/icache.ld" ]; then \
	  want=$$(grep -o '(\.text\.[A-Za-z0-9_.$$]*)' $(BUILD)/icache.ld | tr -d '()' | sort -u); \
	  n=0; miss=0; for s in $$want; do n=$$((n+1)); grep -qF "($$s)" $(MAP) || miss=$$((miss+1)); done; \
	  if [ $$miss -gt 0 ]; then echo "warning: $$miss of $$n sections in $(ICACHE_LAYOUT) are not in the link; the layout is stale, rerun 'make icache'" >&2; fi; \
	fi

$(PROGRAM): $(ELF)
	$(OBJCOPY) -O binary $< $@

$(HUEXE): $(ELF)
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/hu_exe.py $< $@ --inspect

# ---------------------------------------------------------------------------------- disc
pcfx_need_tool = @test -x "$1" || { echo "missing $1; run $(PCFX_TOOLKIT_ROOT)/scripts/build-host-tools.sh" >&2; exit 1; }

ifeq ($(DISC),cdlink)
$(LBA_HEADER): | $(BUILD)
	printf '#ifndef PCFX_LBAS_H\n#define PCFX_LBAS_H\n#define $(LBA_DEFINE) 0u\n#endif\n' > $@

# Remade every time, replaced only when its text changes (a TRACK1_WAV or CDDA_DIR given on the
# command line must reach the disc).
$(CDLINK_TXT): $(PROGRAM) $(LBA_HEADER) $(APPEND) $(PCFX_WARNING) $(MAKEFILE_LIST) pcfx-force | $(OUT)
	@{ printf 'binary %s\nlbaheader %s\nname %s\nmaker homebrew\nmakerid HBR\ncountry 1\nversion 256\ndate %s\n' \
	    '$(call pcfx_from_out,$(PROGRAM))' '$(call pcfx_from_out,$(LBA_HEADER))' '$(DISC_TITLE)' '$(DISC_DATE)'; \
	  for f in $(call pcfx_from_out,$(APPEND)); do printf 'append %s\n' "$$f"; done; \
	  printf 'track1audio %s\n' '$(abspath $(PCFX_WARNING))'; \
	  printf 'cddadir %s\n' '$(or $(abspath $(CDDA_DIR)),-)'; \
	  $(if $(CDDA_HEADER),printf 'cddaheader %s\n' '$(abspath $(CDDA_HEADER))';) } > $@.new
	@cmp -s $@.new $@ || cp $@.new $@
	@rm -f $@.new

# The program embeds the appended files' LBAs and their LBAs depend on its size:
# relink until the generated header stops changing. An unchanged header keeps its old time
# (pcfx-cdlink rewrites it every run), so a second `make` recompiles nothing.
cd: $(CDLINK_TXT)
	$(call pcfx_need_tool,$(CDLINK))
	@for pass in 1 2 3 4; do \
	  for h in $(LBA_HEADER) $(CDDA_HEADER); do cp -p "$$h" "$$h.prev" || exit 1; done; \
	  $(MAKE) --no-print-directory boot || exit 1; \
	  (cd $(OUT) && $(abspath $(CDLINK)) $(abspath $(CDLINK_TXT)) $(DISC_NAME)) >/dev/null || exit 1; \
	  stable=yes; \
	  for h in $(LBA_HEADER) $(CDDA_HEADER); do \
	    if cmp -s "$$h" "$$h.prev"; then touch -r "$$h.prev" "$$h"; else stable=no; fi; \
	  done; \
	  if [ "$$stable" = yes ]; then \
	    $(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/disc/finish_cd.py $(DISC_CUE) $(SECTOR_SIZE) || exit 1; \
	    $(if $(strip $(CD_FINISH)),$(CD_FINISH) || exit 1;) \
	    echo "disc: $(DISC_CUE) (pass $$pass)"; exit 0; fi; \
	done; echo 'Disc headers did not converge' >&2; exit 1
endif

# ------------------------------------------------------------------- pressing (tools/disc/README.md)
# The disc laid out as a plant takes it: 2 s pre-gaps on mode changes, a 2 s post-gap of empty
# sectors at the end of the data, 4 s minimum tracks, raw MODE1/2352 sectors; data LBAs unchanged.
MASTER_DIR      ?= $(if $(filter .,$(OUT)),$(BUILD),$(OUT))/master
DDP_DIR         ?= $(if $(filter .,$(OUT)),$(BUILD),$(OUT))/ddp
.PHONY: master ddp disc-check
disc-check: cd
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/disc/pcfx_master.py check $(DISC_CUE)

master: cd
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/disc/pcfx_master.py master $(DISC_CUE) $(MASTER_DIR) --name $(NAME)

ddp: cd
	$(PYTHON) $(PCFX_TOOLKIT_ROOT)/tools/disc/pcfx_master.py master $(DISC_CUE) $(MASTER_DIR) --name $(NAME) \
	  --ddp $(DDP_DIR) $(if $(OPENDDP),--openddp $(OPENDDP))

ifneq ($(DISC),none)
run: cd
	$(PCFXEMU) $(if $(BIOSDIR),--bios-dir "$(BIOSDIR)") --pcfx --frames $(FRAMES) \
	  --screenshot $(OUT)/$(NAME).png $(abspath $(DISC_CUE))
endif

# ------------------------------------------------------------------- instruction cache
# Trace the current disc in the emulator and write $(ICACHE_LAYOUT); then relink and
# measure (tools/icache/README.md). A stale layout still links, it only loses its gain.
icache: cd
	$(PCFX_TOOLKIT_ROOT)/tools/icache/train.sh $(abspath $(DISC_CUE)) $(MAP) $(ICACHE_LAYOUT) \
	  --at "$(ICACHE_AT)" --fields $(ICACHE_FIELDS) --seconds $(ICACHE_SECONDS) \
	  --work $(BUILD)/icache $(if $(ICACHE_ARGS),-- $(ICACHE_ARGS))

# Simulated misses of the traces from the last `make icache`, and whether every unit of
# $(ICACHE_LAYOUT) landed where it was planned (needs those traces' build).
icache-eval:
	$(PYTHON) -I $(PCFX_TOOLKIT_ROOT)/tools/icache/layout.py --eval \
	  $(foreach at,$(ICACHE_AT),--in $(BUILD)/icache/program.map:$(BUILD)/icache/t$(at).bin) \
	  $(if $(wildcard $(ICACHE_LAYOUT)),--check-ld $(BUILD)/icache.ld)

# ------------------------------------------------------------------- cycle trace / KING write stalls
# `make ktrace` records every instruction of fields KTRACE_AT.. in a profiler build of pcfxemu (with the ELF of the build that
# made the disc); `make kwait` replays it offline: where the cycles go, the CPU stalls between KING writes, and what-ifs
# (tools/v810sim/README.md). Emulator model only, not retail hardware timing.
KTRACE_AT       ?= 2000
KTRACE_FIELDS   ?= 4
KTRACE_ARGS     ?=
KWAIT_ARGS      ?=
KWAIT_SIM       ?=
.PHONY: ktrace kwait
ktrace: cd
	$(PCFX_TOOLKIT_ROOT)/tools/v810sim/ktrace.sh $(abspath $(DISC_CUE)) $(BUILD)/ktrace/trace.kt $(KTRACE_AT) $(KTRACE_FIELDS) $(KTRACE_ARGS)
	cp $(ELF) $(BUILD)/ktrace/program.elf

kwait:
	@[ -f $(BUILD)/ktrace/trace.kt ] || { echo "no trace: make ktrace first"; exit 1; }
	V810_LLVM=$(V810_LLVM) $(PYTHON) -I $(PCFX_TOOLKIT_ROOT)/tools/v810sim/v810sim.py $(BUILD)/ktrace/trace.kt \
	  --elf $(BUILD)/ktrace/program.elf $(KWAIT_ARGS) $(if $(KWAIT_SIM),-- $(KWAIT_SIM))

clean::
	rm -rf $(BUILD)
	rm -f $(ELF) $(MAP) $(PROGRAM) $(DISC_CUE) $(OUT)/$(DISC_NAME).bin $(OUT)/$(DISC_NAME)_t01.bin $(OUT)/$(NAME).png $(HUEXE)

# ---- check loop: scripts/pcfx-fx.py over $(FX_CATALOG) (one line per scene against a blessed baseline)
FX_CATALOG      ?= fx.txt
FX_SEL          ?=
FX              ?= FX_CATALOG=$(abspath $(FX_CATALOG)) $(PYTHON) $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-fx.py
fx-check:
	$(FX) check $(FX_SEL)
fx-bless:
	$(FX) bless $(FX_SEL)
fx-list:
	$(FX) list
fx-look:
	$(FX) look $(SCENE)$(if $(SCENE),,$(word 1,$(FX_SEL)))
fx-anim:
	$(FX) anim $(SCENE)$(if $(SCENE),,$(word 1,$(FX_SEL)))
