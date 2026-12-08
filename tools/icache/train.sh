#!/usr/bin/env bash
# Train an instruction-cache layout for one PC-FX program (the V810 icache: 1 KB, direct mapped).
#   tools/icache/train.sh DISC.cue PROGRAM.map OUT.ld [options]
#     --at "F1 F2 ..."   fields at which to start a trace (default "2000"; the BIOS boot takes ~1700 fields); traces run in parallel
#     --fields N         fields traced at each point (default 40)
#     --seconds S        optimiser search budget (default 90)
#     --work DIR         where traces and the log go (default: next to the map)
#   Extra arguments after `--` go to layout.py (e.g. --validate, --keep-current).
# The disc must be the build whose map is given, linked with -ffunction-sections (scripts/pcfx-rules.mk
# does both). Re-link afterwards: the rules INCLUDE OUT.ld into the .text of the linker script. Then
# measure: a retrained layout is not always faster than the one it replaces.
set -euo pipefail
source "$(dirname "$0")/../../scripts/lib.sh"
[[ $# -ge 3 ]] || pcfx_die "usage: $0 DISC.cue PROGRAM.map OUT.ld [--at \"F...\"] [--fields N] [--seconds S] [--work DIR] [-- layout.py args]"
CUE=$1 MAP=$(realpath "$2") OUT=$3; shift 3
AT=2000 FIELDS=40 SECS=90 WORK=
while [[ $# -gt 0 ]]; do
    case $1 in
        --at) AT=$2; shift 2 ;; --fields) FIELDS=$2; shift 2 ;; --seconds) SECS=$2; shift 2 ;;
        --work) WORK=$2; shift 2 ;; --) shift; break ;; *) pcfx_die "unknown option $1" ;;
    esac
done
WORK=${WORK:-$(dirname "$MAP")/icache}
mkdir -p "$WORK"
cp "$MAP" "$WORK/program.map"                      # the traces belong to this map
H=$(dirname "$0")
pids=(); for at in $AT; do "$H/mktrace.sh" "$CUE" "$WORK/t$at.bin" "$at" "$FIELDS" & pids+=($!); done
for p in "${pids[@]}"; do wait "$p"; done
ARGS=(); for at in $AT; do ARGS+=(--in "$WORK/program.map:$WORK/t$at.bin"); done
LLVM=${V810_LLVM:-$PCFX_TOOLCHAIN_DIR/v810-llvm}
V810_READELF=${V810_READELF:-$LLVM/bin/llvm-readelf} python3 -I "$H/layout.py" "${ARGS[@]}" -o "$OUT" --seconds "$SECS" "$@" |
    tee "$WORK/layout.log" | grep -E 'RESULT|trace [0-9]|wrote|VALIDATION'
