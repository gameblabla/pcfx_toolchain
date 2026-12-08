#!/usr/bin/env bash

set -euo pipefail

PCFX_REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PCFX_BUILD_DIR="${PCFX_BUILD_DIR:-$PCFX_REPO_ROOT/build}"
PCFX_TOOLCHAIN_DIR="${PCFX_TOOLCHAIN_DIR:-$PCFX_REPO_ROOT/toolchain}"
PCFX_BIN_DIR="$PCFX_TOOLCHAIN_DIR/bin"
PCFX_SDK_DIR="$PCFX_TOOLCHAIN_DIR/sdk"

pcfx_die() {
    echo "pcfx-toolkit: $*" >&2
    exit 1
}

pcfx_need_command() {
    command -v "$1" >/dev/null 2>&1 || pcfx_die "required command not found: $1"
}

# V810 LLVM (https://github.com/gameblabla/v810-llvm-pcfx): clang + ld.lld.
PCFX_V810_TARGET="v810-unknown-pcfx"
PCFX_LLVM_REPO="${V810_LLVM_REPO:-https://github.com/gameblabla/v810-llvm-pcfx.git}"
PCFX_LLVM_REF="${V810_LLVM_REF:-b1171198a04bf52d43bf3f49f938b9e0160c3d43}"

pcfx_find_toolchain() {
    local candidate
    local candidates=(
        "${V810_LLVM:-}"
        "$PCFX_TOOLCHAIN_DIR/v810-llvm"
        "/opt/v810-llvm"
    )
    for candidate in "${candidates[@]}"; do
        if [[ -n "$candidate" && -x "$candidate/bin/clang" && -x "$candidate/bin/ld.lld" ]]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

pcfx_require_toolchain() {
    local found
    found="$(pcfx_find_toolchain || true)"
    [[ -n "$found" ]] || pcfx_die "V810 LLVM toolchain not found; set V810_LLVM or run scripts/build-toolchain.sh"
    printf '%s\n' "$found"
}

# newlib (libc/libm/libsim) + libgcc + headers. The pcfx LLVM target uses the
# v810-gcc ABI and _ symbol prefix, so it links against these GCC-built libs.
pcfx_find_sysroot() {
    local candidate
    for candidate in "${V810_SYSROOT:-}" "$PCFX_TOOLCHAIN_DIR/v810-sysroot"; do
        if [[ -n "$candidate" && -f "$candidate/lib/libc.a" && -f "$candidate/lib/libgcc.a" ]]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

pcfx_require_sysroot() {
    local found
    found="$(pcfx_find_sysroot || true)"
    [[ -n "$found" ]] || pcfx_die "V810 sysroot (newlib/libgcc) not found; set V810_SYSROOT or run scripts/build-toolchain.sh"
    printf '%s\n' "$found"
}

# Legacy v810-gcc install; used only as the source of the newlib/libgcc sysroot.
pcfx_find_gcc() {
    local candidate
    for candidate in "${V810_GCC:-}" "${V810GCC:-}" "$PCFX_TOOLCHAIN_DIR/v810-gcc" "/opt/v810-gcc"; do
        if [[ -n "$candidate" && -f "$candidate/v810/lib/libc.a" ]]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

# Files of an LLVM install that PC-FX builds need (the full install is ~4 GB).
pcfx_llvm_trimmed_copy() {
    local src="$1" dst="$2" name
    rm -rf "$dst"
    mkdir -p "$dst/bin" "$dst/lib"
    for name in clang clang-[0-9]* clang++ clang-cpp lld ld.lld llvm-ar llvm-ranlib \
                llvm-objcopy llvm-strip llvm-objdump llvm-nm llvm-readobj llvm-readelf \
                llvm-size llvm-addr2line llvm-symbolizer llvm-mc; do
        for f in "$src"/bin/$name; do
            [[ -e "$f" || -L "$f" ]] && cp -a "$f" "$dst/bin/"
        done
    done
    cp -a "$src/lib/clang" "$dst/lib/"
}

pcfx_bundled_tool() {
    local name="$1"
    if [[ -x "$PCFX_BIN_DIR/$name" ]]; then
        printf '%s\n' "$PCFX_BIN_DIR/$name"
        return 0
    fi
    if [[ -x "$PCFX_REPO_ROOT/vendor/pcfxemu/$name" ]]; then
        printf '%s\n' "$PCFX_REPO_ROOT/vendor/pcfxemu/$name"
        return 0
    fi
    return 1
}

pcfx_submodule_ready() {
    local path="$1"
    [[ -f "$path/.git" || -d "$path/.git" ]]
}

pcfx_hash_tree() {
    local root="$1"
    (cd "$root" && find . -type f -print0 | sort -z | xargs -0 sha256sum)
}
