#!/usr/bin/env bash
# Instruction-fetch trace of a PC-FX disc for tools/icache/layout.py:
#   tools/icache/mktrace.sh DISC.cue OUT.bin [warm fields=1750] [traced fields=40] [max refs=60000000]
# Runs WARM fields in the normal headless emulator (state saved), then TRACED fields in a copy of
# vendor/pcfxemu patched to log every instruction fetch (pcfxemu_trace.patch), built on first use
# into $PCFX_BUILD_DIR/pcfxemu-trace. The trace belongs to the link map of the build that made the disc.
# Environment: PCFX_BIOS_DIR (BIOS images, never in this repo), MKTRACE_COMMANDS=FILE (pad command
# list for the warm-up run, pcfx-headless --commands), TRACE_EMU_SRC (emulator source to patch).
set -euo pipefail
source "$(dirname "$0")/../../scripts/lib.sh"

[[ $# -ge 2 ]] || pcfx_die "usage: $0 DISC.cue OUT.bin [warm fields] [traced fields] [max refs]"
CUE=$(realpath "$1"); OUTF=$(realpath -m "$2")
WARM=${3:-1750}; FIELDS=${4:-40}; MAXR=${5:-60000000}
SRC=${TRACE_EMU_SRC:-$PCFX_REPO_ROOT/vendor/pcfxemu}
HL=${PCFX_HEADLESS:-$PCFX_BIN_DIR/pcfx-headless}
[[ -x "$HL" ]] || pcfx_die "pcfx-headless is not built; run scripts/build-headless.sh"
T=${PCFX_BUILD_DIR:-$PCFX_REPO_ROOT/build}/pcfxemu-trace
mkdir -p "$(dirname "$T")"
BIOS=(); [[ -n "${PCFX_BIOS_DIR:-}" ]] && BIOS=(--bios-dir "$PCFX_BIOS_DIR")

exec 9> "$T.lock"; flock 9          # parallel traces: one builds the emulator, the others wait
if [[ ! -x $T/pcfx-headless-trace ]]; then
    rm -rf "$T"; mkdir -p "$T"
    (cd "$SRC" && tar cf - --exclude=build --exclude=.git --exclude=web --exclude=wasm --exclude=captures --exclude='*.zip' .) | (cd "$T" && tar xf -)
    (cd "$T" && patch -p1 < "$PCFX_REPO_ROOT/tools/icache/pcfxemu_trace.patch" >/dev/null &&
     make -f Makefile.headless PROFILE=1 PRGNAME=pcfx-headless-trace BUILD_DIR=build/h -j"$(nproc)" >build.log 2>&1) ||
        pcfx_die "trace emulator build failed: $T/build.log"
fi
exec 9>&-

ST=$(mktemp "${TMPDIR:-/tmp}/pcfx_trace_state.XXXXXX")
SAVES=$(mktemp -d "${TMPDIR:-/tmp}/pcfx_trace_saves.XXXXXX")
trap 'rm -rf "$ST" "$SAVES"' EXIT
"$HL" --pcfx "${BIOS[@]}" --save-dir "$SAVES" ${MKTRACE_COMMANDS:+--commands "$MKTRACE_COMMANDS"} \
    --frames "$WARM" --state-out "$ST" "$CUE" >/dev/null 2>&1
V810_TRACE_OUT=$OUTF V810_TRACE_MAX=$MAXR "$T/pcfx-headless-trace" --pcfx "${BIOS[@]}" --save-dir "$SAVES" \
    --state-in "$ST" --frames "$FIELDS" "$CUE" >/dev/null 2>&1
[[ -s $OUTF ]] || pcfx_die "no trace written ($OUTF)"
echo "trace $OUTF: $(( $(stat -c %s "$OUTF") / 4 )) refs"
