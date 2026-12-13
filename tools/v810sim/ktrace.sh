#!/usr/bin/env bash
# Cycle trace of a PC-FX disc for tools/v810sim (v810sim.py / v810sim.c):
#   tools/v810sim/ktrace.sh DISC.cue OUT.kt [first field=3000] [fields=4] [emulator arguments, e.g. --pad SELECT]
# Runs the disc from power-on in a profiler build of pcfxemu (pcfx-headless-prof) that has V810_KTRACE_OUT, trace format v2
# (pcfxemu docs/v810-ktrace.md) and writes every instruction of fields FIRST..FIRST+FIELDS-1 (~5 MB a field). The trace
# belongs to the build of the program that made the disc: keep its ELF with it (v810sim.py --elf).
# Environment: PCFX_HEADLESS_PROF (the emulator; default $PCFX_EMU_DIR/pcfx-headless-prof, else toolchain/bin), PCFX_BIOS_DIR.
set -euo pipefail
source "$(dirname "$0")/../../scripts/lib.sh"

[[ $# -ge 2 ]] || pcfx_die "usage: $0 DISC.cue OUT.kt [first field] [fields] [emulator args...]"
CUE=$(realpath "$1"); OUTF=$(realpath -m "$2"); shift 2
FROM=3000; FIELDS=4
[[ $# -gt 0 && $1 =~ ^[0-9]+$ ]] && { FROM=$1; shift; }
[[ $# -gt 0 && $1 =~ ^[0-9]+$ ]] && { FIELDS=$1; shift; }
EMU=${PCFX_HEADLESS_PROF:-}
[[ -z $EMU && -n ${PCFX_EMU_DIR:-} ]] && EMU=$PCFX_EMU_DIR/pcfx-headless-prof
[[ -z $EMU ]] && EMU=$PCFX_BIN_DIR/pcfx-headless-prof
[[ -x $EMU ]] || pcfx_die "no profiler emulator at $EMU (make -f Makefile.headless PROFILE=1 PRGNAME=pcfx-headless-prof in pcfxemu)"
grep -q V810_KTRACE_OUT "$EMU" || pcfx_die "$EMU has no V810_KTRACE_OUT: rebuild it from a pcfxemu with trace format v2 (2026-12-13)"
BIOS=(); [[ -n "${PCFX_BIOS_DIR:-}" ]] && BIOS=(--bios-dir "$PCFX_BIOS_DIR")
SAVES=$(mktemp -d "${TMPDIR:-/tmp}/pcfx_ktrace_saves.XXXXXX")
trap 'rm -rf "$SAVES"' EXIT
rm -f "$OUTF"; mkdir -p "$(dirname "$OUTF")"
V810_KTRACE_OUT=$OUTF V810_KTRACE_FROM=$FROM V810_KTRACE_FIELDS=$FIELDS "$EMU" --pcfx "${BIOS[@]}" --save-dir "$SAVES" \
    --frames $((FROM + FIELDS + 1)) "$@" "$CUE" 2>&1 >/dev/null | grep '^V810_KTRACE' || true
[[ -s $OUTF ]] || pcfx_die "no trace written ($OUTF)"
echo "trace $OUTF: fields $FROM..$((FROM + FIELDS - 1)), $(( $(stat -c %s "$OUTF") / 1048576 )) MB"
