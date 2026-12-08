#!/usr/bin/env bash
# Install the V810 LLVM toolchain into toolchain/v810-llvm and the newlib/libgcc
# sysroot into toolchain/v810-sysroot.
#
# Compiler (pick one; default: keep an existing toolchain/v810-llvm, else use
# $V810_LLVM with --link):
#   --link PATH    symlink toolchain/v810-llvm to an existing LLVM install
#                  (no copy; for local work trees with a shared install)
#   --copy PATH    copy the parts of an existing LLVM install PC-FX builds use
#   --build        git clone github.com/gameblabla/v810-llvm-pcfx at
#                  $V810_LLVM_REF into build/, build it, and copy it in
#   --prebuilt [PATH]
#                  copy a prebuilt V810 LLVM install (default: $V810_PREBUILT,
#                  else ../v810-llvm/pcfx-v810-llvm/install next to this repo's
#                  parent directory, else the build/ install from --build)
#
# Skills: after the toolchain, PCFX_Skills/ is mirrored into .agents, .codex and
# .opencode by scripts/sync-agent-skills.sh (skip with --no-skills).
#
# Sysroot (newlib libc/libm/libsim + libgcc + headers, built with v810-gcc;
# the v810-unknown-pcfx clang target is ABI-compatible with them; their
# relocations are adjusted for ld.lld by tools/v810-gnu-relocs-for-lld.py):
#   --sysroot-from PATH   copy from an existing v810-gcc install
#   --sysroot-build       build vendor/v810-gcc once to produce it
#   default: keep an existing sysroot, else copy from a v810-gcc found via
#            V810_GCC, toolchain/v810-gcc or /opt/v810-gcc.

set -euo pipefail
source "$(dirname "$0")/lib.sh"

llvm_mode=""
llvm_path=""
sysroot_mode=""
sysroot_path=""
sync_skills=1
prebuilt_default="$PCFX_REPO_ROOT/../v810-llvm/pcfx-v810-llvm/install"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --link|--copy) llvm_mode="${1#--}"; llvm_path="${2:-}"; shift 2 ;;
        --build) llvm_mode=build; shift ;;
        --prebuilt)
            llvm_mode=copy
            if [[ $# -gt 1 && "$2" != --* ]]; then llvm_path="$2"; shift 2; else shift; fi
            ;;
        --sysroot-from) sysroot_mode=copy; sysroot_path="${2:-}"; shift 2 ;;
        --sysroot-build) sysroot_mode=build; shift ;;
        --no-skills) sync_skills=0; shift ;;
        *) pcfx_die "usage: $0 [--prebuilt [PATH] | --link PATH | --copy PATH | --build] [--sysroot-from GCC_PATH | --sysroot-build] [--no-skills]" ;;
    esac
done

mkdir -p "$PCFX_TOOLCHAIN_DIR"
llvm_dest="$PCFX_TOOLCHAIN_DIR/v810-llvm"

if [[ -z "$llvm_mode" ]]; then
    if [[ -x "$llvm_dest/bin/clang" ]]; then
        llvm_mode=keep
    elif [[ -n "${V810_PREBUILT:-}" && -x "$V810_PREBUILT/bin/clang" ]]; then
        llvm_mode=copy
        llvm_path="$V810_PREBUILT"
    elif [[ -n "${V810_LLVM:-}" ]]; then
        llvm_mode=link
        llvm_path="$V810_LLVM"
    elif [[ -x "$prebuilt_default/bin/clang" ]]; then
        llvm_mode=copy
        llvm_path="$prebuilt_default"
    else
        pcfx_die "no toolchain/v810-llvm; pass --prebuilt [PATH], --link PATH, --copy PATH or --build"
    fi
fi

if [[ "$llvm_mode" == copy && -z "$llvm_path" ]]; then
    # --prebuilt without a path, or copy chosen above with a default path
    llvm_path="${V810_PREBUILT:-$prebuilt_default}"
fi

case "$llvm_mode" in
    keep)
        echo "TOOLCHAIN keeping $llvm_dest"
        ;;
    link|copy)
        [[ -x "$llvm_path/bin/clang" && -x "$llvm_path/bin/ld.lld" ]] \
            || pcfx_die "not a V810 LLVM install (needs bin/clang, bin/ld.lld): $llvm_path"
        llvm_path="$(cd "$llvm_path" && pwd -P)"
        rm -rf "$llvm_dest"
        if [[ "$llvm_mode" == link ]]; then
            ln -s "$llvm_path" "$llvm_dest"
            echo "TOOLCHAIN linked $llvm_dest -> $llvm_path"
        else
            pcfx_llvm_trimmed_copy "$llvm_path" "$llvm_dest"
            echo "TOOLCHAIN copied $llvm_path -> $llvm_dest"
        fi
        ;;
    build)
        pcfx_need_command git
        pcfx_need_command cmake
        pcfx_need_command ninja
        src="$PCFX_BUILD_DIR/v810-llvm-pcfx"
        mkdir -p "$PCFX_BUILD_DIR"
        if [[ ! -d "$src/.git" ]]; then
            git init -q "$src"
            git -C "$src" remote add origin "$PCFX_LLVM_REPO"
        fi
        echo "TOOLCHAIN fetching $PCFX_LLVM_REPO $PCFX_LLVM_REF"
        git -C "$src" fetch --depth 1 origin "$PCFX_LLVM_REF"
        git -C "$src" checkout -q --force FETCH_HEAD
        echo "TOOLCHAIN building LLVM for V810 (long build; set JOBS to limit parallelism)"
        (cd "$src" && ./build-pcfx-v810-llvm.sh)
        pcfx_llvm_trimmed_copy "$src/pcfx-v810-llvm/install" "$llvm_dest"
        echo "TOOLCHAIN built and copied into $llvm_dest"
        ;;
esac
"$llvm_dest/bin/clang" --version | head -1

sysroot_dest="$PCFX_TOOLCHAIN_DIR/v810-sysroot"
if [[ -z "$sysroot_mode" ]]; then
    if [[ -f "$sysroot_dest/lib/libc.a" && -f "$sysroot_dest/lib/libgcc.a" ]]; then
        sysroot_mode=keep
    else
        sysroot_mode=copy
        sysroot_path="$(pcfx_find_gcc || true)"
        [[ -n "$sysroot_path" ]] || pcfx_die "no v810-gcc install to take newlib/libgcc from; pass --sysroot-from PATH or --sysroot-build"
    fi
fi

if [[ "$sysroot_mode" == build ]]; then
    pcfx_need_command curl
    work="$PCFX_BUILD_DIR/v810-gcc-source"
    mkdir -p "$PCFX_BUILD_DIR"
    if [[ ! -x "$work/build_compiler.sh" ]]; then
        cp -a "$PCFX_REPO_ROOT/vendor/v810-gcc/." "$work/"
        rm -f "$work/.git"
    fi
    echo "SYSROOT building newlib/libgcc from vendor/v810-gcc (multi-stage GCC build)"
    (cd "$work" && ./build_compiler.sh)
    sysroot_path="$work/v810-gcc"
    sysroot_mode=copy
fi

if [[ "$sysroot_mode" == copy ]]; then
    [[ -f "$sysroot_path/v810/lib/libc.a" ]] || pcfx_die "not a v810-gcc install (no v810/lib/libc.a): $sysroot_path"
    libgcc="$(find "$sysroot_path/lib/gcc/v810" -name libgcc.a -print -quit)"
    [[ -n "$libgcc" ]] || pcfx_die "no libgcc.a under $sysroot_path/lib/gcc/v810"
    rm -rf "$sysroot_dest"
    mkdir -p "$sysroot_dest/lib"
    cp -a "$sysroot_path/v810/include" "$sysroot_dest/include"
    for lib in libc.a libm.a libg.a libsim.a libnosys.a; do
        [[ -f "$sysroot_path/v810/lib/$lib" ]] && cp "$sysroot_path/v810/lib/$lib" "$sysroot_dest/lib/"
    done
    cp "$libgcc" "$sysroot_dest/lib/libgcc.a"
    # GNU as and LLVM disagree on where a 16-bit immediate relocation points;
    # rewrite the GCC-built archives so ld.lld patches the right halfword.
    pcfx_need_command python3
    python3 -I "$PCFX_REPO_ROOT/tools/v810-gnu-relocs-for-lld.py" "$sysroot_dest"/lib/*.a
    cp "$PCFX_REPO_ROOT/vendor/v810-gcc/COPYING"* "$sysroot_dest/" 2>/dev/null || true
    echo "SYSROOT installed newlib/libgcc from $sysroot_path into $sysroot_dest"
else
    echo "SYSROOT keeping $sysroot_dest"
fi

if [[ "$sync_skills" == 1 ]]; then
    "$PCFX_REPO_ROOT/scripts/sync-agent-skills.sh"
fi
