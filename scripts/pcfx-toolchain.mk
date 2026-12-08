# Shared V810 LLVM settings for PC-FX projects.
#
#   PCFX_TOOLKIT_ROOT ?= /path/to/pcfx_toolchain
#   include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-toolchain.mk
#
# Override V810_LLVM, V810_SYSROOT, LIBGAMEFX or LIBGAMEFX_BUILD from the
# environment or command line. The PC-FX library is libgamefx (vendor/libgamefx,
# a fixed fork of libpcfx with the same headers); scripts/build-sdk.sh builds
# it into $(LIBGAMEFX_BUILD). The compiler is clang from https://github.com/gameblabla/v810-llvm-pcfx
# with the v810-unknown-pcfx target: v810-gcc calling convention and the GNU
# leading-underscore symbol prefix, so it links against libgamefx and the
# GCC-built newlib/libgcc in V810_SYSROOT.

PCFX_TOOLKIT_ROOT ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
V810_LLVM         ?= $(PCFX_TOOLKIT_ROOT)/toolchain/v810-llvm
V810_SYSROOT      ?= $(PCFX_TOOLKIT_ROOT)/toolchain/v810-sysroot
LIBGAMEFX         ?= $(PCFX_TOOLKIT_ROOT)/vendor/libgamefx
LIBGAMEFX_BUILD   ?= $(LIBGAMEFX)/build
V810_TARGET       := v810-unknown-pcfx

CC                := $(V810_LLVM)/bin/clang --target=$(V810_TARGET)
# .S/.s files go through clang's integrated assembler (with the C preprocessor).
AS                := $(CC) -c
AR                := $(V810_LLVM)/bin/llvm-ar
LD                := $(V810_LLVM)/bin/ld.lld
OBJCOPY           := $(V810_LLVM)/bin/llvm-objcopy
OBJDUMP           := $(V810_LLVM)/bin/llvm-objdump
NM                := $(V810_LLVM)/bin/llvm-nm
SIZE              := $(V810_LLVM)/bin/llvm-size

# Equivalent of v810-gcc -msda=N: objects up to N bytes go in gp-relative
# .sdata/.sbss (gp is set up by libgamefx crt0 and ldscripts/v810.x).
PCFX_SDA          ?= 256
PCFX_SDA_FLAGS    := -mllvm -v810-sda-threshold=$(PCFX_SDA)

PCFX_CFLAGS       = -I$(LIBGAMEFX)/include -isystem $(V810_SYSROOT)/include \
                     $(PCFX_SDA_FLAGS)
PCFX_LDSCRIPT     ?= $(LIBGAMEFX)/ldscripts/v810.x
PCFX_CRT0         ?= $(LIBGAMEFX_BUILD)/crt0.o
PCFX_LDFLAGS      = -T$(PCFX_LDSCRIPT) -L$(LIBGAMEFX_BUILD) -L$(V810_SYSROOT)/lib \
                     $(PCFX_CRT0)
PCFX_LIBS         := -lgamefx -lc -lsim -lgcc
