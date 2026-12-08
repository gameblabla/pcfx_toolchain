#!/usr/bin/env bash
# run_mini.sh DIR CASE TAG [TIMEOUT_S]: reset the mini repo, install skills, opencode (local model) on cases/CASE/task.md, score with make fx-check
set -u
S=${S:-$(cd "$(dirname "$0")" && pwd)/out}
D=$1; CASE=$2; TAG=$3; TO=${4:-2400}
OUT=$S/results/$CASE.$TAG; mkdir -p $OUT
cd $D || exit 1
git checkout -q -- . && git clean -fdq -e out -e .opencode -e build
rm -rf .opencode; mkdir -p .opencode/skills
cp -a /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/pcfx-* .opencode/skills/
cp /home/anonymous/Documents/DEV/pcfx_toolchain/PCFX_Skills/SKILLS.md .opencode/PCFX_SKILLS_ROUTER.md
make -s cd >/dev/null 2>&1
timeout $TO opencode run --auto --archived -m local/qwen3.8-27b --format json "$(cat $D/TASK.md)" > $OUT/session.jsonl 2> $OUT/stderr.txt
echo "opencode exit $?" > $OUT/status
git diff > $OUT/diff.patch
make -s fx-check > $OUT/fx.txt 2>&1
cat $OUT/status $OUT/fx.txt; git diff --stat | tail -1
