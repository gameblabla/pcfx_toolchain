# Generic PC-98 x86-16 Static Recompilation Helpers

Game-agnostic building blocks extracted from the PC-98 -> PC-FX porting workflow:

- **`disasm_16.py`** (requires `capstone`): recursive-descent 16-bit x86 tracer
  for any `.COM`, flat binary, or EXEPACK-unpacked `.EXE`. Discovers functions,
  direct call graph, indirect calls, `INT` vectors, and `IN`/`OUT` hardware ports.
- **`flow.py`** (requires `capstone`): whole-program x86-16 stack, value/bitmask,
  and register/flag liveness analyzer used before emitting C code.

Typical workflow:

```sh
# 1. Unpack executable if EXEPACKed or Okumura LZSS compressed
python3 tools/pc98/exepack.py game.exe build/game.bin
python3 tools/pc98/unlz.py module.com build/module.bin

# 2. Trace functions, INT calls, and PC-98 I/O ports
python3 tools/pc98/recomp/disasm_16.py build/game.bin --entry 0x0 -o build/cfg.json

# 3. For .COM files loaded at CS:0100:
python3 tools/pc98/recomp/disasm_16.py build/module.bin --base 0x100 --entry 0x100 -o build/mod_cfg.json
```

Keep game-specific hook tables (replacing DOS `INT 21h`, GDC/VRAM, OPNA ports, and
custom dispatch tables) inside the game project's own `src/logic.c` and `tools/`.
