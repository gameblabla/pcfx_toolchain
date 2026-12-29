#!/usr/bin/env bash
# v810sim against the emulator it replays: cache-off fetch from RAM and BIOS ROM, and --uncached as a prediction. Needs a BIOS (PCFX_BIOS_DIR or ~/.pcfxemu).
set -euo pipefail
source "$(dirname "$0")/../../scripts/lib.sh"
H=$(cd "$(dirname "$0")" && pwd); B=$PCFX_TOOLCHAIN_DIR/v810-llvm/bin; EMU=${PCFX_HEADLESS_PROF:-$PCFX_BIN_DIR/pcfx-headless-prof}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; BIOS=${PCFX_BIOS_DIR:-$HOME/.pcfxemu}
cc -O2 -Wall -o "$W/sim" "$H/v810sim.c"
# "on": the same program, but its ldsr turns the cache on
cp "$H/test/cacheoff.S" "$W/off.S"; sed 's/^ mov 0, r13/ mov 2, r13/' "$W/off.S" > "$W/on.S"
for x in off on; do
    "$B/clang" --target=v810-unknown-pcfx -c "$W/$x.S" -o "$W/$x.o"
    "$B/ld.lld" --image-base=0 -Ttext=0x8000 -e _start "$W/$x.o" -o "$W/$x.elf"; "$B/llvm-objcopy" -O binary "$W/$x.elf" "$W/$x.pcfxboot"
    V810_KTRACE_OUT=$W/$x.kt V810_KTRACE_FROM=5 V810_KTRACE_FIELDS=3 "$EMU" --bios-dir "$BIOS" --save-dir "$W" --pcfxboot --frames 10 "$W/$x.pcfxboot" > /dev/null 2>&1
done
python3 - "$W" <<'P'
import re, subprocess, sys
w = sys.argv[1]; bad = 0
def sim(*a): return subprocess.run([w + "/sim", *a, "--quiet"], capture_output=True, text=True).stdout
def rate(o, name): m = re.search(rf"^{name}: (\d+) cycles.*?(\d+) instructions", o, re.M); return int(m[1]) / int(m[2])
off, on = sim(w + "/off.kt"), sim(w + "/on.kt", "--uncached", "8000-8100")
for name, o in (("cache off", off), ("cache on", on)):
    ok = "(exact)" in o; bad |= not ok; print(f"{name}: identity {'exact' if ok else 'DIFFERENT'}")
n = int(re.search(r"prefetch queue\): (\d+) of", off)[1]); bad |= n > 0; print(f"cache-off model: {n} instructions differ")
a, b = rate(off, "trace"), rate(on, "what-if"); bad |= abs(b / a - 1) > 0.01
print(f"--uncached predicts {b:.3f} clk an instruction, really {a:.3f}: {100 * (b / a - 1):+.1f}% (limit 1%)"); sys.exit(1 if bad else 0)
P
