---
name: pcfx-low-ram
description: The 32 KB of main RAM below the program (0x0000-0x7FFF) - which part is safe, how that was tested, who else writes there (BIOS, crt0, .zdata/.zbss), and how to use it for r0-relative hot state, tables and interrupt save areas. Also the limits at the top of RAM. Use when out of RAM, when hot V810 code spends instructions building addresses, when choosing an address for an interrupt handler's block, or when something below 0x8000 gets corrupted. Ships lowtest.c.
---

# Low RAM: the 32 KB below the program

Programs load at 0x8000. What is below is ordinary RAM, and nearly all of it is yours.

## 1. The map

| Range | Once your program runs |
|---|---|
| `0x0000`-`0x7BFF` | **Safe.** libgamefx's linker script puts `.zdata`/`.zbss` here from 0 up (empty unless you use them): start above `__zdaend` |
| `0x7C00`-`0x7DFF` | Usable with care: at start crt0 may put the disc's directory sector here (§3) |
| `0x7E00`-`0x7EFF` | Passed the same tests, but one project counts it as the BIOS's. Leave it if you can |
| `0x7F00`-`0x7FFF` | **BIOS. Never touch**: its data and the RAM vector table (0x7FD8) that interrupts go through |

What has been tested:

- **Real console**: projects with their state at `0x1000`-`0x3FFF`, a line table from `0x6000`, interrupt
  blocks at `0x7A00`-`0x7BFF` and a crash record at `0x7C00`-`0x7CFF` ran (2026-12). Those ranges work in use. Nobody has
  filled the whole area with a pattern on a console.
- **pcfxemu with the retail BIOS** (2026-12-28, `lowtest.c`): `0x0000`-`0x7EFF` filled, then a save and a load on `/SRAM`, the same on
  an FX-BMP (`/CARD`), a CD read, display and pad set-up. Not one byte changed. A deliberate write was found.
- **Not tested**: BIOS services other than the file system, the CD player or menu if you return to them, PC-FXGA.

So: keep things there that can be **rebuilt**, or run the test with what your program calls.

## 2. Why use it

`r0` is always 0 and a displacement is signed 16 bits, so everything below 0x8000 is reached with no base register:

```asm
	ld.w	0x7000[r0], r10         /* one instruction, no register, no wait for the base */
	movhi	hi(_state), r0, r10     /* a global: two, a register, and more of the 1 KB cache */
	ld.w	lo(_state)[r10], r10
```

In order of what it gave:

1. **Hot state of the inner loops and lists between them.** Keep it in **one 2 KiB DRAM page** (for example 0x7000-0x77FF): loads that stay in
   a page avoid the page penalty. One software renderer moved its per-view state and its run list here as part of a
   change that took 24% off a frame; the low RAM share was not measured alone.
2. **Interrupt handlers**: `st.w r10, 0x7BC0[r0]` saves a register with no stack and no base. The block shares the page of the
   vector table the interrupt just went through ([pcfx-affine-floor] §4 has a whole handler).
3. **Tables** that would fill the 2 MB: up to 31 KB back for the heap.
4. A record that a crash handler leaves for the next start (crt0 clears below 0x7C00, §3).

**From C, use constant addresses.** clang does not know that a `.zbss` symbol is near 0: it emits `movhi` + `movea` as for any global
(checked with the toolkit's compiler, 2026-12-28). A constant address becomes one `ld.w 0x7000[r0]`:

```c
/* low.h: the only place that gives out addresses below 0x8000 */
#define LOW_STATE   0x7000u                  /* one DRAM page */
#define LOW_IRQ     0x7BC0u
typedef struct { int x, y; unsigned short run[32]; } LowState;
#define low         (*(LowState *)LOW_STATE)
_Static_assert(LOW_STATE + sizeof(LowState) <= 0x7800u, "low RAM: state leaves its page");
```

Assembly includes the same header for the numbers. `.zbss` is still right for large tables when the linker should place them; do not mix
both without checking `__zdaend` in the map against your lowest constant.

## 3. Who writes there at start

libgamefx's `crt0`, in this order:

1. if the halfword at 0x7C00 is 0, it copies 512 bytes from 0x6600 to 0x7C00 (the disc's second sector, a directory, as the
   firmware left it);
2. stops for ever if `__zdaend > __zdalimit` (0x7C00; `--defsym __zdalimit=` changes it): **a hang before `main` after adding
   `.zbss` data is this**;
3. copies `.zdata` and **clears the rest up to 0x7C00**, then `.bss` and all RAM up to the stack pointer.

So nothing below 0x7C00 lives through a program start. Constant addresses have no initialiser: fill them in `main`, before
interrupts that use them are on.

**Treat it as a cache.** Keep a `low_valid` flag in ordinary RAM, set it to 0 before you hand control to BIOS code you have not tested, and refill
when it is 0. It costs one test a level or frame.

## 4. Testing your program

```c
lowtest_fill();                     /* first thing in main */
my_save_code();   lowtest_scan(0);
my_cd_code();     lowtest_scan(1);
```

Add `lowtest.c` to the sources, run, `--dump ram ram.bin`, and read `g_lowtest` at its address in the linker map: `changed[k]` must be 0, else
`first[k]`..`last[k]` tells where. Show that it can fail: write to one address between the fill and the last scan.
On a console print the struct on the screen; that result would settle what §1 leaves open.

## 5. The top of RAM

- The stack starts at 0x200000 and goes down.
- From **0x1F0000** up the BIOS has its work area while it loads the program: `__end` must stay below, or the BIOS overwrites the program
  it is loading. Gate it in the Makefile from the map.
- After start it is ordinary RAM (stack, heap). A block kept there across a program change needs a stack that starts below it, since crt0
  clears up to the stack pointer. In pcfxemu a reset left 0x1F1E40-0x1FFE9F alone; not known for a console.

## Related

[pcfx-v810-performance] (DRAM pages, cache) · [pcfx-affine-floor] (interrupt block) · [pcfx-freestanding-runtime] ·
[pcfx-cd-assets] §4 (the 2 MB budget) · [pcfx-backup-saves].
