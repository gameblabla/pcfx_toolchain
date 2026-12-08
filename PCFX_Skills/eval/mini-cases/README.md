# Mini replay cases: can the local model reproduce a real FE_game optimisation?

Each case is a tiny PC-FX project holding only the relevant FE_game code, built in ~20 s
and scored by `make fx-check` (scripts/pcfx-fx.py): `bench=` fields for the work,
`check=` a checksum of every picture that must stay the same.

| case | source | baseline | reference fix (`reference-fix.patch`, FE_game 5b294b5) |
|---|---|---|---|
| mapbench | FE_game maprend.c/maprend8.c/mr_span8.S, synthetic 24x24 map, 48 pictures | 484 | 475 (magic divisions by fx, 2fx, fy) |

Run: copy the case to a scratch dir, `git init` + commit it (the runner resets it), `make cd fx-check fx-bless` once for the baseline, then:
`./run_mini.sh /path/to/copy-of-mapbench mapbench r1 3600` (opencode, local model at 127.0.0.1:8080).

Rounds (local Qwen via opencode, 2026-12-08):
- r0 (whole FE_game worktree, 10-min builds): timeout, no change.
- r1: found the clang memset idiom (12%), clear rewrite with an alignment bug -> check DIFF. -> skills: copy-paste clear, measure early;
  toolchain: loop idioms off by default.
- r2: spent the hour on the bench's own checksum loop -> harness: checksum not timed.
- r3: PASS 484 -> 481, check same: wall()'s per-column / fy as a magic divide (one of the reference's three).
Lesson: compare on a trained icache layout (`make icache`): on an untrained one the reference fix measured +3% (layout noise).
