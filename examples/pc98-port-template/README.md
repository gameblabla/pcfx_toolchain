# PC-98 -> PC-FX 480i Mixed-Mode Port Template

Starter project using the verified header-only helpers in `examples/pc98-common/`.

- `src/main.c` — initializes KING (256x512 8bpp) + dual 7 MHz VDCs (480i) via
  `pcfx_mixed_480i.h`, polls input, and runs `game_tick()` / `game_draw()` on field sync.
- `src/game_logic.h` / `src/game_logic.c` — clean, hardware-free game logic seam.

Build:

```sh
make cd
```

Pre-build check:

```sh
python3 ../../tools/pc98/pcfx_lint.py .
```
