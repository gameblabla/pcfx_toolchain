---
name: pcfx-bringup
description: Create a new PC-FX homebrew project from zero, or fix boot/link/CD-image failures. Covers the toolchain, the linker script, crt0, the mixed-mode disc build, and a verified-working 256x240 8bpp template that boots, draws and reads the pad. Use this FIRST for any new project, and whenever a program fails to boot, shows only the BIOS logo, hangs at a black screen, or the CD image is malformed.
---

# Bring-up: from empty directory to a booting PC-FX disc

**Never start from a blank file.** Copy the verified template in this skill, build it,
see it on screen, and only then change it. Bring-up has many independent ways to fail
silently (no affine coefficients, no microprogram, wrong palette, wrong disc layout) and
debugging all of them at once from a blank page does not work.

This evidence discipline also applies when bringing up an existing user project or
refactoring a working project. For hardware-facing decisions, follow the precedence in
`PCFX_Skills/AGENTS.md`: original Japanese Hudson Soft manuals in
`DOCUMENTATION/ORIGINAL_JPN/`, confirmed real-hardware tests, `vendor/pcfxemu/`, then
SDK/local evidence. Existing project code and a clean emulator run are evidence to
inspect, not authority over the manuals or hardware tests.

## 1. Copy the template

```bash
cp -r "$PCFX_SKILLS/pcfx-bringup/template" mygame
cd mygame
make PCFX_TOOLKIT_ROOT="$PCFX_TOOLKIT_ROOT" cd   # -> game.cue + track BINs
make run                             # build + screenshot in the emulator
```

The template (`template/src/main.c`) is a **confirmed-working** 256×240 8bpp double-buffered
bitmap: it clears the screen, draws a moving box, reads the pad, and paces on the Tetsu
raster. It is the shortest correct path to pixels on this machine.

## 2. What the build actually does

```
main.c  --clang ---->  main.o       (--target=v810-unknown-pcfx)
        --ld.lld  -->  game.elf     (linker script + crt0 + libs)
        --llvm-objcopy-> game.program.bin  (raw image)
        --pcfx-cdlink-large + finish_cd.py --> game.cue + track BINs
```

| Piece | Value | Why |
|---|---|---|
| Compiler | V810 LLVM `clang --target=v810-unknown-pcfx` | from `scripts/pcfx-toolchain.mk` (`toolchain/v810-llvm`); v810-gcc ABI and `_` symbol prefix |
| CFLAGS | `$(PCFX_CFLAGS) -O2 -Wall -std=gnu99` | `PCFX_CFLAGS` adds libgamefx/newlib includes and `-mllvm -v810-sda-threshold=256` (gp-relative small globals, = GCC `-msda=256`) |
| Linker script | `vendor/libgamefx/ldscripts/v810.x` | defines RAM layout, `__gp`, stack |
| Startup | `$(LIBGAMEFX_BUILD)/crt0.o` (`PCFX_CRT0`) | **must be first object**; sets up gp/sp and calls `main` |
| Libraries | `-lgamefx -lc -lsim -lgcc` | in this order; libc/libgcc come from `toolchain/v810-sysroot` |
| Disc tools | `pcfx-cdlink-large`, `finish_cd.py` | run by the shared Makefile |

Use `scripts/pcfx-rules.mk` and run `make cd`. Track 1 is the bundled generic
eSpeak NG warning. Track 2 contains the boot program and all `APPEND` files in
one MODE1/2352 track. Music starts on track 3, with two short demo WAVs by default.
Keep the CUE and **every** referenced BIN together.

```sh
make cd MODE1=1                     # MODE1/2048 fallback for CD-R testing
make cd TRACK1_WAV=my-warning.wav   # replace the warning
make cd CDDA_DIR=music              # replace demo tracks with sorted WAVs
make cd CDDA_DIR=                   # omit music
make disc-check
```

Set `APPEND` before including the rules. Keep only the startup program in the BIOS
load. The generated `build/lbas.h` counts the actual warning and the embedded
150-sector pre-gap. The rules relink until addresses settle. Both formats carry
2048 user bytes per sector and use identical logical addresses. Never hard-code
the first data LBA. Use the TOC and the linked offset for relocated discs.

`pcfx-cdlink` prints `Code+data Size:` and `Stack+heap Free Space:`, but this
**does not account for `.bss`**. A measured game port printed 935,936 free
bytes when `__end` reached `0x21c4a0`, 115,872 bytes past the PC-FX's 2 MB RAM.
It linked and made a disc but remained black through 6,500 emulator fields.
Read `__end` from the final linker map and reserve space below `0x200000` for
the stack and heap. The port's `tools/check_ram_layout.py` rejects builds with
less than 64 KiB above `__end`; its current measured end is `0x1e2490`, leaving
121,712 bytes. A successful link or `pcfx-cdlink` line alone is no boot proof.

## 3. The mandatory KING BG0 init sequence

Use this sequence for the template's rotated bitmap. BG0 and its subscreen
share scroll but have separate sizes and addresses. Missing sub setup can
leave only the edges blank when scrolling or rotating beyond the main image
in endless mode. Mirror the CG address on flips to repeat the same page.

```c
king_init();
tetsu_init();
king_set_kram_pages(0, 0, 0, 0);              /* scsi, bg, rainbow, adpcm */
king_set_bg_mode(KING_BGMODE_256_PAL, 0, 0, 0);
king_set_bg_size(KING_BG0, KING_BGSIZE_256, KING_BGSIZE_256,
                 KING_BGSIZE_256, KING_BGSIZE_256);   /* (h, w, subh, subw) */
king_set_bat_cg_addr(KING_BG0, 0, PAGE_BASE >> 10); /* CG address is in 1024-word units */
king_set_bat_cg_addr(KING_BG0SUB, 0, PAGE_BASE >> 10);
king_set_scroll(KING_BG0, 0, 0);

/* 8 ROTATE microprogram slots then NOPs -- without this BG0 shows garbage. */
for (i = 0; i < 8;  i++) microprogram[i] = KING_CODE_ROTATE;
for (;     i < 16; i++) microprogram[i] = KING_CODE_NOP;
king_disable_microprogram();
king_write_microprogram(microprogram, 0, 16);
king_enable_microprogram();

king_set_bg_prio(KING_BGPRIO_0, KING_BGPRIO_HIDE,
                 KING_BGPRIO_HIDE, KING_BGPRIO_HIDE, 1);

/* Affine coefficients 0x38..0x3d, 8.8 fixed. libgamefx has NO helper for these;
 * write them raw. A=D=0x100 is 1:1. Omitting them = blank screen. */
king_reg16(0x38, 0x0100); king_reg16(0x39, 0x0000);
king_reg16(0x3a, 0x0000); king_reg16(0x3b, 0x0100);
king_reg16(0x3c, 0x0000); king_reg16(0x3d, 0x0000);

tetsu_set_king_palette(0, 0, 0, 0);
tetsu_set_video_mode(TETSU_LINES_262, 0, TETSU_DOTCLOCK_5MHz,
                     TETSU_COLORS_256, TETSU_COLORS_16,
                     0, 0, 1 /*bg0 on*/, 0, 0, 0, 0);
```

`king_reg16` is three lines of inline asm (in the template) because KING is I/O, not memory:

```c
static void king_reg16(u16 reg, u16 value) {
    __asm__ volatile ("out.h %[reg], 0x600[r0]\n"
                      "out.h %[value], 0x604[r0]\n"
                      : : [reg] "r" (reg), [value] "r" (value));
}
```

For KRAM drawing, copy the template's `kram_set_write_inline()`,
`kram_begin_burst()`, and `kram_write_latched()` helpers. They set KRAM_AWR once,
latch KRAM_DATA once, and stream `out.h` stores with KING auto-increment. Do not put
`king_set_kram_write()` or `king_kram_write()` in a hot per-word loop; retain those
libgamefx calls only for cold/simple paths or a `HOST_TEST` fallback. The template also
keeps the background static and erases the previous square on each hidden page, rather
than clearing all 30720 words every frame.

**On real hardware** also call `king_set_kram_mode()` for 4-Mbit mode before any other
KRAM access — doom-pcfx found addressing defects without it (`Program KRAM into 4-Mbit
mode; drop the phantom "A16 hole"`). The emulator is more forgiving than silicon here.

## 4. Boot failure decision tree

| Symptom | Cause |
|---|---|
| Screenshot shows the **PC-FX logo** | You screenshotted too early. BIOS boot is ~1200 frames — use `--frames 1800`. **Not a bug.** |
| Black screen forever | Missing affine coefficients, missing microprogram, or `bg0_disp=0` in `tetsu_set_video_mode`. |
| Garbage / noise on screen | Microprogram not written or not enabled; or BAT/CG address points at unwritten KRAM. |
| Right colours, wrong hues | Palette guessed by hand. Use `pcfx-yuv-palette`'s converter. |
| Boots then hangs | Check final map `__end` against `0x200000` first; a large `.bss` can silently consume the stack. Then check the `__gp` window and any large small-data objects. Moving buffers to the heap does not fix an exhausted 2 MB RAM budget. |
| `pcfx-cdlink` errors / disc won't load | `cdlink.txt` `binary` path wrong, missing track BIN, or outdated host tools. |
| Link error `undefined reference to main` | `crt0.o` missing or not first in the link line. |

## 5. Rules

- **Get a solid colour on screen before writing any game logic.** Verify with a screenshot.
- **One change, then a screenshot.** Bring-up bugs do not compose.
- Don't invent KING register numbers. The map is in `[pcfx-king-framebuffer]` and
  `vendor/doompcfx/platform/` and `vendor/libpcfx/docs/`; chip manuals are in
  `DOCUMENTATION/`.
- `vendor/libpcfx/examples/` is the ground truth for correct sequences — `030_king_bg0_512x256_8bpp`
  for a bitmap, `020_vdc_simple_background` / `021_vdc_simple_sprite` for tiles and sprites.

## Related

[pcfx-emulator-testing] to run it · [pcfx-king-framebuffer] to draw · [pcfx-yuv-palette]
for colour · [pcfx-frame-timing] for pacing · [pcfx-cd-assets] for loading data.
