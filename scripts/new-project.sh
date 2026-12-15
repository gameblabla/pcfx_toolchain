#!/usr/bin/env bash

set -euo pipefail
source "$(dirname "$0")/lib.sh"

project_name="${1:-}"
project_path="${2:-}"
[[ -n "$project_name" ]] || pcfx_die "usage: $0 NAME [DESTINATION]"
if [[ -z "$project_path" ]]; then
    project_path="$PCFX_REPO_ROOT/$project_name"
fi
[[ ! -e "$project_path" ]] || pcfx_die "destination already exists: $project_path"

mkdir -p "$project_path"
cp -a "$PCFX_REPO_ROOT/examples/hello/"{Makefile,README.md,src} "$project_path/"
cat > "$project_path/TOOLKIT_ORIGIN.txt" <<EOF
Generated from pcfx_toolchain/examples/hello.
Set PCFX_TOOLKIT_ROOT (or V810_LLVM, V810_SYSROOT, LIBGAMEFX and CDLINK) as needed,
then run: make cd
EOF
# Out-of-tree projects find the toolkit through PCFX_TOOLKIT_ROOT.
sed -i "s|^PCFX_TOOLKIT_ROOT ?= \$(abspath ../..)|PCFX_TOOLKIT_ROOT ?= $PCFX_REPO_ROOT|" \
    "$project_path/Makefile"
echo "created $project_path"
