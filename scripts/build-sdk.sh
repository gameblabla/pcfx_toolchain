#!/usr/bin/env bash

set -euo pipefail
source "$(dirname "$0")/lib.sh"

toolchain_path="$(pcfx_require_toolchain)"
pcfx_need_command make

mkdir -p "$PCFX_TOOLCHAIN_DIR" "$PCFX_SDK_DIR"
export V810_LLVM="$toolchain_path"

# libgamefx is the library the examples and new projects link (-lgamefx).
GFX="$PCFX_REPO_ROOT/vendor/libgamefx"
echo "SDK     building libgamefx with $V810_LLVM ($PCFX_V810_TARGET)"
make -C "$GFX" clean all V810_LLVM="$V810_LLVM"
# libpcfx stays for Doom PC-FX (vendor/doompcfx links ../libpcfx/libpcfx.a).
echo "SDK     building libpcfx (Doom PC-FX) with $V810_LLVM"
make -C "$PCFX_REPO_ROOT/vendor/libpcfx" clean all V810_LLVM="$V810_LLVM"

rm -rf "$PCFX_SDK_DIR/include" "$PCFX_SDK_DIR/ldscripts"
mkdir -p "$PCFX_SDK_DIR/include" "$PCFX_SDK_DIR/ldscripts"
rm -f "$PCFX_SDK_DIR/libpcfx.a" "$PCFX_SDK_DIR/LICENSE.libpcfx"
cp -a "$GFX/include/." "$PCFX_SDK_DIR/include/"
cp -a "$GFX/ldscripts/." "$PCFX_SDK_DIR/ldscripts/"
cp "$GFX/build/libgamefx.a" "$PCFX_SDK_DIR/libgamefx.a"
cp "$GFX/build/crt0.o" "$PCFX_SDK_DIR/crt0.o"
cp "$GFX/LICENSE" "$PCFX_SDK_DIR/LICENSE.libgamefx"
echo "SDK     installed in $PCFX_SDK_DIR"
