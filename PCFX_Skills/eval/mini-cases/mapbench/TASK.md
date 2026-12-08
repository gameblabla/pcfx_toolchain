You are in a small PC-FX (NEC V810) benchmark project. Read AGENTS.md, then the PC-FX skill router .opencode/PCFX_SKILLS_ROUTER.md, and load the skills it routes you to for performance work (files in .opencode/skills/*/SKILL.md).

Goal: make the map renderer faster. `make fx-check` prints the fields 48 pictures take (now 484, lower is better). Every picture must stay identical: the line must end with "check same". A baseline is already blessed.

Rules:
- Change only files in src/. Do not edit fx.txt, the Makefile or the baseline.
- Run `make prof` first to see where the time goes.
- After each change run `make fx-check`. Keep a change only if the number goes down and it says "check same"; otherwise undo it.
- You may keep several changes. Do not commit. Finish with a short summary: each change and the number before and after.
