#!/usr/bin/env bash
# Sync PCFX_Skills into the agent skill folders and commit the skills.
# Edit skills in PCFX_Skills/ only. Nothing is pushed.
#
# usage: scripts/update-skills.sh [--force] [commit message]
#   --force  overwrite copies that were edited directly in a skill folder

set -euo pipefail

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$repo_root"

force=0
if [[ ${1-} == --force ]]; then
    force=1
    shift
fi
message=${1:-"Update PC-FX skills"}

mirrors=(.agents/skills .opencode/skills .codex/skills)
# eval run logs and session transcripts stay local
paths=(PCFX_Skills "${mirrors[@]}" ':(exclude)PCFX_Skills/eval/*/out/**')

# The sync overwrites the mirrors (cp -a keeps mtimes, so a newer copy was edited there).
if ((!force)); then
    for mirror in "${mirrors[@]}"; do
        for source_dir in PCFX_Skills/*/; do
            skill=$(basename "$source_dir")
            [[ -f $source_dir/SKILL.md && -d $mirror/$skill ]] || continue
            while IFS= read -r -d '' copy; do
                source=PCFX_Skills/${copy#"$mirror"/}
                [[ $copy == */__pycache__/* ]] && continue
                if [[ ! -e $source ]] || { [[ $copy -nt $source ]] && ! cmp -s "$copy" "$source"; }; then
                    printf 'edited or added outside PCFX_Skills: %s\n' "$copy" >&2
                    printf 'move the change into PCFX_Skills, or pass --force to discard it\n' >&2
                    exit 1
                fi
            done < <(find "$mirror/$skill" -type f -print0)
        done
    done
fi

./scripts/sync-agent-skills.sh

git add -A -- "${paths[@]}"
if git diff --cached --quiet -- "${paths[@]}"; then
    echo "no skill changes to commit"
    exit 0
fi
git commit -m "$message" -- "${paths[@]}"
