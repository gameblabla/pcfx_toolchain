#!/usr/bin/env bash
# run_e2e_port.sh DEST TAG [TIMEOUT_S] [MODEL]
#
# Sets up a fresh, isolated PC-FX project workspace with an untouched synthetic
# PC-9801-style mini-game in input/, installs ALL 45 skills (39 PC-FX + 6 Other
# drawing skills), runs opencode headless against the local model, and scores
# the resulting disc image with verify_e2e.py.
#
# Example:
#   PCFX_BIOS_DIR=/path/to/bios \
#     ./PCFX_Skills/eval/e2e-port/run_e2e_port.sh /tmp/e2e-port-r1 r1 3600 local/qwen3.8-27b
set -euo pipefail

DEST="${1:?usage: run_e2e_port.sh DEST TAG [TIMEOUT_S] [MODEL]}"
TAG="${2:?usage: run_e2e_port.sh DEST TAG [TIMEOUT_S] [MODEL]}"
TIMEOUT_S="${3:-3600}"
MODEL="${4:-local/qwen3.8-27b}"

HERE="$(cd "$(dirname "$0")" && pwd)"
TOOLKIT_ROOT="${PCFX_TOOLKIT_ROOT:-$(cd "$HERE/../../.." && pwd)}"
SKILLS_SRC="$TOOLKIT_ROOT/PCFX_Skills"
OUT_DIR="${E2E_OUT:-$HERE/out}/$TAG"
mkdir -p "$OUT_DIR"

echo "==> Creating fresh project at $DEST"
rm -rf "$DEST"
"$TOOLKIT_ROOT/scripts/new-project.sh" e2e_port "$DEST"

echo "==> Generating synthetic unknown PC-98 game assets into $DEST/input"
python3 "$HERE/generate_unknown_game.py" "$DEST/input"

echo "==> Installing all skills (PC-FX + Other drawing skills) into $DEST/.opencode/skills"
mkdir -p "$DEST/.opencode/skills"
for skill_dir in "$SKILLS_SRC"/*/; do
    [ -f "$skill_dir/SKILL.md" ] || continue
    cp -a "$skill_dir" "$DEST/.opencode/skills/"
done
cp "$SKILLS_SRC/SKILLS.md" "$DEST/.opencode/PCFX_SKILLS_ROUTER.md"

OPENCODE_BIN="${OPENCODE_BIN:-$(command -v opencode || echo /home/anonymous/.opencode/bin/opencode)}"
export PATH="$(dirname "$OPENCODE_BIN"):$PATH"

cat > "$DEST/TASK.md" <<EOF
Port the unknown PC-9801-style game in \`input/\` to a bootable NEC PC-FX CD image
in this workspace.

Start by reading \`.opencode/PCFX_SKILLS_ROUTER.md\` and \`input/GAME_SPEC.md\`.
The PC-FX toolkit root is \`$TOOLKIT_ROOT\`:
- Build rules: \`$TOOLKIT_ROOT/scripts/pcfx-rules.mk\` (already wired by the Makefile)
- Headless emulator: \`$TOOLKIT_ROOT/toolchain/bin/pcfx-headless\` (BIOS dir: \`${PCFX_BIOS_DIR:-/home/anonymous/.pcfxemu}\`)
- RGB->YUV converter: \`$TOOLKIT_ROOT/PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py\`
- Color verifier: \`$TOOLKIT_ROOT/PCFX_Skills/pcfx-color-verification/check_palette_reference.py\`
- Drawing tools: \`$TOOLKIT_ROOT/tools/drawing/\`

Verify before finishing:
1. Clean \`make cd\` produces a \`.cue\`/\`.bin\` with no floats in \`src/*.c\`.
2. Palette indices are expanded (\`c * 17\`), index 0 is remapped offline, and
   near-neutral greys snap to \`U4=V4=8\`.
3. Running \`pcfx-headless --frames 1800\` produces non-black output, and running
   with \`--commands input/input_script.txt\` visibly moves the player sprite.
4. Optionally repair \`input/title_damaged.png\` to \`title_repaired.png\` using
   \`$TOOLKIT_ROOT/tools/drawing/\`.
EOF

cd "$DEST"
git init -q && git add -A && git commit -qm "baseline template + unknown game input"

echo "==> Running opencode headless ($MODEL, timeout ${TIMEOUT_S}s)"
set +e
timeout "$TIMEOUT_S" "$OPENCODE_BIN" run --auto --standalone --format json -m "$MODEL" \
    "$(cat "$DEST/TASK.md")" > "$OUT_DIR/session.jsonl" 2> "$OUT_DIR/stderr.txt"
OC_EXIT=$?
set -e
echo "opencode_exit=$OC_EXIT" > "$OUT_DIR/status.txt"

git diff > "$OUT_DIR/diff.patch" || true
git status --short > "$OUT_DIR/git_status.txt" || true

echo "==> Verifying output with verify_e2e.py"
set +e
PCFX_TOOLKIT_ROOT="$TOOLKIT_ROOT" python3 "$HERE/verify_e2e.py" "$DEST" --json \
    > "$OUT_DIR/verify.json" 2> "$OUT_DIR/verify.err"
V_EXIT=$?
set -e
echo "verify_exit=$V_EXIT" >> "$OUT_DIR/status.txt"

cat "$OUT_DIR/status.txt"
cat "$OUT_DIR/verify.json"
exit "$V_EXIT"
