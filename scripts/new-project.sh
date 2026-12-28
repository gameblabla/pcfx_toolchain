#!/usr/bin/env bash

set -euo pipefail
source "$(dirname "$0")/lib.sh"

template="hello"
args=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --template)
            template="${2:-}"
            shift 2
            ;;
        *)
            args+=("$1")
            shift
            ;;
    esac
done

project_name="${args[0]:-}"
project_path="${args[1]:-}"
[[ -n "$project_name" ]] || pcfx_die "usage: $0 [--template hello|pc98-480i] NAME [DESTINATION]"
if [[ -z "$project_path" ]]; then
    project_path="$PCFX_REPO_ROOT/$project_name"
fi
[[ ! -e "$project_path" ]] || pcfx_die "destination already exists: $project_path"

case "$template" in
    hello)     tpl_dir="$PCFX_REPO_ROOT/examples/hello" ;;
    pc98-480i) tpl_dir="$PCFX_REPO_ROOT/examples/pc98-port-template" ;;
    *)         pcfx_die "unknown template: $template (expected hello or pc98-480i)" ;;
esac

mkdir -p "$project_path"
cp -a "$tpl_dir/"{Makefile,README.md,src} "$project_path/"
cat > "$project_path/TOOLKIT_ORIGIN.txt" <<EOF
Generated from pcfx_toolchain/examples/$(basename "$tpl_dir").
Set PCFX_TOOLKIT_ROOT (or V810_LLVM, V810_SYSROOT, LIBGAMEFX and CDLINK) as needed,
then run: make cd
EOF
# Out-of-tree projects find the toolkit through PCFX_TOOLKIT_ROOT.
sed -i "s|^PCFX_TOOLKIT_ROOT *?= \$(abspath ../..)|PCFX_TOOLKIT_ROOT ?= $PCFX_REPO_ROOT|" \
    "$project_path/Makefile"
sed -i "s|^NAME *?= .*|NAME              ?= $project_name|" \
    "$project_path/Makefile"
echo "created $project_path (template: $template)"
