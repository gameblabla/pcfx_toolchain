#!/usr/bin/env bash

# Source this file from a shell:
#   source scripts/env.sh

PCFX_ENV_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=lib.sh
source "$PCFX_ENV_ROOT/scripts/lib.sh"
set +e

if PCFX_ENV_TOOLCHAIN="$(pcfx_find_toolchain)"; then
    export V810_LLVM="$PCFX_ENV_TOOLCHAIN"
    export PATH="$V810_LLVM/bin:$PATH"
else
    echo "env.sh: no V810 LLVM toolchain found; run scripts/build-toolchain.sh" >&2
fi
if PCFX_ENV_SYSROOT="$(pcfx_find_sysroot)"; then
    export V810_SYSROOT="$PCFX_ENV_SYSROOT"
else
    echo "env.sh: no V810 sysroot (newlib/libgcc) found; run scripts/build-toolchain.sh" >&2
fi

export PCFX_TOOLKIT_ROOT="$PCFX_ENV_ROOT"
export LIBGAMEFX="${LIBGAMEFX:-$PCFX_ENV_ROOT/vendor/libgamefx}"
export LIBGAMEFX_BUILD="${LIBGAMEFX_BUILD:-$LIBGAMEFX/build}"
# libpcfx is kept only for Doom PC-FX.
export LIBPCFX="${LIBPCFX:-$PCFX_ENV_ROOT/vendor/libpcfx}"
export PCFX_HEADLESS="${PCFX_HEADLESS:-$PCFX_ENV_ROOT/toolchain/bin/pcfx-headless}"
export PCFX_CDLINK_LARGE="${PCFX_CDLINK_LARGE:-$PCFX_ENV_ROOT/toolchain/bin/pcfx-cdlink-large}"

echo "PC-FX environment: root=$PCFX_TOOLKIT_ROOT libgamefx=$LIBGAMEFX" >&2
echo "PC-FX environment: V810_LLVM=${V810_LLVM:-} V810_SYSROOT=${V810_SYSROOT:-}" >&2
