#!/usr/bin/env bash

set -euo pipefail
source "$(dirname "$0")/lib.sh"

pcfx_need_command tar
pcfx_need_command sha256sum

mkdir -p "$PCFX_TOOLCHAIN_DIR" "$PCFX_REPO_ROOT/dist"

if [[ -x "$PCFX_BIN_DIR/pcfx-headless" ]]; then
    echo "PACKAGE using bundled binaries from $PCFX_TOOLCHAIN_DIR"
else
    echo "PACKAGE warning: no pcfx-headless bundled; archive will remain source-only for that component" >&2
fi

# toolchain/v810-llvm may be a symlink to a full (~4 GB) LLVM install; the
# release carries only the parts PC-FX builds use, staged as a real directory.
stage_dir="$PCFX_BUILD_DIR/release-stage"
rm -rf "$stage_dir"
mkdir -p "$stage_dir/toolchain"
if llvm_path="$(pcfx_find_toolchain)" && [[ -x "$PCFX_TOOLCHAIN_DIR/v810-llvm/bin/clang" ]]; then
    pcfx_llvm_trimmed_copy "$(cd "$PCFX_TOOLCHAIN_DIR/v810-llvm" && pwd -P)" "$stage_dir/toolchain/v810-llvm"
    echo "PACKAGE including V810 LLVM toolchain (trimmed from $llvm_path)"
else
    echo "PACKAGE warning: no toolchain/v810-llvm; run scripts/build-toolchain.sh to include it" >&2
fi
if [[ -f "$PCFX_TOOLCHAIN_DIR/v810-sysroot/lib/libc.a" ]]; then
    echo "PACKAGE including V810 newlib/libgcc sysroot"
else
    echo "PACKAGE warning: no toolchain/v810-sysroot; run scripts/build-toolchain.sh to include it" >&2
fi

(cd "$PCFX_TOOLCHAIN_DIR" && find bin sdk v810-sysroot -type f -print0 2>/dev/null | sort -z | xargs -0 -r sha256sum) \
    > "$PCFX_TOOLCHAIN_DIR/SHA256SUMS"
(cd "$stage_dir/toolchain" && find v810-llvm -type f -print0 2>/dev/null | sort -z | xargs -0 -r sha256sum) \
    >> "$PCFX_TOOLCHAIN_DIR/SHA256SUMS"

release_version="${PCFX_RELEASE_VERSION:-$(date -u +%Y%m%d)}"
release_name="pcfx-toolkit-$release_version"
release_path="$PCFX_REPO_ROOT/dist/$release_name.tar.gz"
rm -f "$release_path"

release_paths=(
    .agents/skills
    .gitignore
    .gitmodules
    .opencode/skills
    AGENTS.md
    DOCUMENTATION
    LICENSES.md
    Makefile
    PCFX_Skills
    README.md
    examples
    scripts
    toolchain
    tools
    vendor
)

release_tar="${release_path%.gz}"
rm -f "$release_tar"
tar -cf "$release_tar" \
    --exclude-vcs-ignores \
    --exclude='toolchain/v810-llvm' --exclude='toolchain/v810-gcc' \
    --exclude='DOCUMENTATION/PCFX_SCSI_Research' --exclude='DOCUMENTATION/PCFX_SCSI_Research/*' \
    --exclude='*local-command*' --exclude='*codex-session*' \
    --exclude='[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9]-*' \
    --exclude='*.pcfx-session' --exclude='*/scratch' --exclude='*/scratch/*' \
    --exclude='.git' --exclude='*/.git' --exclude='*/.git/*' \
    --exclude='*/build' --exclude='*/build/*' \
    --exclude='*/__pycache__' --exclude='*/__pycache__/*' \
    --exclude='examples/after-school-green' --exclude='examples/after-school-green/*' \
    --exclude='examples/*/*.o' \
    --exclude='examples/*/*.elf' \
    --exclude='examples/*/*.map' \
    --exclude='examples/*/*.bin' \
    --exclude='examples/*/*.cue' \
    --exclude='examples/*/*.ex' \
    --exclude='examples/*/out.bin' \
    --exclude='examples/*/lbas.h' \
    --exclude='examples/*/assets/*.dat' \
    --exclude='vendor/*/src/*.o' \
    --exclude='vendor/*/*.a' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/*.bin' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/*.cue' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/assets' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/assets/*' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/validation' \
    --exclude='vendor/pcfx_rainbow_mp2_adpcm/validation/*' \
    --exclude='pcfx.rom' --exclude='*/pcfx.rom' \
    --exclude='pcfxbios.bin' --exclude='*/pcfxbios.bin' \
    --exclude='pcfxv101.bin' --exclude='*/pcfxv101.bin' \
    --exclude='pcfx_bios.bin' --exclude='*/pcfx_bios.bin' \
    --exclude='pcfxga.rom' --exclude='*/pcfxga.rom' \
    --exclude='pcfxga.bin' --exclude='*/pcfxga.bin' \
    -C "$PCFX_REPO_ROOT" \
    "${release_paths[@]}"
if [[ -d "$stage_dir/toolchain/v810-llvm" ]]; then
    tar -rf "$release_tar" -C "$stage_dir" toolchain/v810-llvm
fi
gzip -n "$release_tar"
rm -rf "$stage_dir"

sha256sum "$release_path" > "$release_path.sha256"
echo "PACKAGE wrote $release_path"
echo "PACKAGE wrote $release_path.sha256"
