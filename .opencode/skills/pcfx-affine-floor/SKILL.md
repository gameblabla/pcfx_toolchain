---
name: pcfx-affine-floor
description: A textured perspective floor (mode-7 style ground) on PC-FX for almost no CPU - KING BG0 in rotation mode with its affine registers (A B C D, 0x38..0x3B) rewritten every scanline by a one-line timer interrupt, a per-field table built in C, the minimal V810 handler, phasing the timer from the field interrupt, and the traps (KING select register, raster double-read, RAM loads behind KING writes). Use for any ground plane, road, sea or ceiling under or behind software 3D; copy-paste code from FE_game's battle and map.
---

# Perspective floor with KING's rotating BG and a line interrupt

A camera without roll sees each screen row of a level floor as an **affine slice** of the
floor texture. KING BG0 can draw a rotated/scaled BG; rewriting its affine matrix for
every line turns it into a true perspective plane — the CPU writes 4 registers per line
and draws **zero** floor pixels. FE_game battle: whole screen of floor for ~100 clk/line
(~7% of the CPU), map: same handler on a 512-texel floor. Method originally from
StarSoldier3D (`mode7.c`). Source: FE_game `pcfx/src/floor7.[ch]`, `pcfx/asm/floor7_irq.S`,
`pcfx/src/prog/battle.c` (`setup_video`, `field_irq`).

**ANTI-PATTERN:** rasterizing the floor in software (span per row, texel per pixel).
At 256 px x 120 rows that is the whole frame budget. Use the hardware.

## 1. What KING samples (pcfxemu king.c, ROTCODE_PRE; per line, from the registers)

```
u = (XS - CX) A + (row + YS - CY) B + 256 CX        (1/256 texel)
v = (row + YS - CY) D + (XS - CX) C + 256 CY
per column: u += A, v += C ; outside the main area use the rule below
registers: 0x30 XS, 0x31 YS, 0x38 A, 0x39 B, 0x3A C, 0x3B D, 0x3C CX, 0x3D CY
latched at the end of HSYNC of each line (~pos 1245 of 1365 clk)
```

**Check the map edges first.** HuC6272 (C6272_2 §3.6.5) defines BG0 register
`0x16` bit 0. Clear gives transparency outside the main screen. Set tiles the
**subscreen** there at its own size during scrolling or rotation. The modulo
math below assumes the same map on both screens. On a console a rotated
256-colour BAT floor went black where rows crossed a 1024×1024 map with
zero sub size and unset bases. Older emulator builds repeated the main map.

For a repeating tiled floor, use this placement on entry and after map changes.
Both inputs are aligned KRAM word addresses. Test negative coordinates and
coordinates beyond the right and bottom edges.

```c
king_set_bg_size(KING_BG0, height, width, height, width);
king_set_bat_cg_addr(KING_BG0,    bat_word >> 10, cg_word >> 10);
king_set_bat_cg_addr(KING_BG0SUB, bat_word >> 10, cg_word >> 10);
```

Trick: set **CX = CY = XS = 0 and YS = K0 once**. Then a row starts at `(k B, k D)` with
`k = K0 + row`, and the handler only writes **A B C D**. Since u/v are modulo the floor
(65536 in 1/256 texel for a 256-texel floor), solve `B = start / k (mod 2^16)`: for odd k
multiply by the modular inverse; for `k = 2^e k'` round `start / 2^e` first.
K0 = 257 keeps every k in 257..496 off multiples of 256 (worst row 1/4 texel off).
For a 512-texel floor solve modulo 2^17.

## 2. Setup (once)

```c
/* BG0 = the floor: 256-colour (or 16/64K) in rotation mode; microprogram uses KING_CODE_ROTATE in BG0's slots */
for (j = 0; j < 8; j++) mp[j] = KING_CODE_BG1_CG_0 + j;      /* whatever else you show */
for (j = 8; j < 16; j++) mp[j] = KING_CODE_ROTATE;
king_set_bg_mode(KING_BGMODE_256_PAL, ...);
king_set_bg_size(KING_BG0, KING_BGSIZE_256, KING_BGSIZE_256, KING_BGSIZE_256, KING_BGSIZE_256);
king_set_bat_cg_addr(KING_BG0, 0, FLOOR_KRAM >> 10);
king_set_bat_cg_addr(KING_BG0SUB, 0, FLOOR_KRAM >> 10);
pfx_king_reg(0x16, 1);                                       /* BG0 endless: the floor repeats */
pfx_king_reg(0x38, 0x100); pfx_king_reg(0x39, 0); pfx_king_reg(0x3A, 0); pfx_king_reg(0x3B, 0x100);
pfx_king_reg(0x3C, 0); pfx_king_reg(0x3D, 0); pfx_king_reg(0x30, 0);   /* CX CY XS = 0 */
pfx_king_reg(0x31, K0);                                      /* YS = K0 (257) */
/* the timer interrupt (level 9) -> the raw asm handler; KING field interrupt -> C */
irq_set_raw_handler(0x9, floor_tmr_entry);
irq_set_handler(0xD, field_irq);
```

Above the horizon hide BG0 (KING reg 0x12 priorities): sky/other layer shows there; the
first floor line's interrupt switches 0x12 on.

## 3. The per-field table (C, built when the camera changes)

One entry per **raster counter value** (264), each `{A, B, C, D, ...ctl}` = 16 bytes, so
the handler indexes by `(raster & 0x3FE0) >> 1`. Indexing by the counter makes a late
or missed interrupt correct itself.

Per screen row y (camera: right r, up u, forward f in Q14, focal fx fy, eye height h):
```
ray(y)  = f + r * kx + u * (cy - y)/fy        (kx: column 0's offset)
dy      = ray.y            ; if dy >= -eps: no floor (above horizon) -> A=B=C=D=0
dist    = h / -dy          ; beyond FAR: no floor
A = dist * r.x * tpu / fx  ; C = dist * r.z * tpu / fx       (per column step, 1/256 texel)
u0 = eye.x*tpu + dist*ray.x*tpu ; v0 likewise             (row start)
B = solve(y, u0) ; D = solve(y, v0)                         (section 1)
```
Copy FE_game `f7_build` (`src/floor7.c`) — it already has the fixed-point details:
* `(dist * qa) >> 35` as the **high word of `mul`** (`mul_hi`, r30), not a 64x64 product
  (12 → 8 multiplies a row);
* the per-row `u * vy * rky` products as **running sums** (vy steps by 2 a row);
* `tpu` a power of two: a shift;
* **rebuild only when the camera changed** (was 4% of the battle bench);
* interlace: two tables, one per field parity (odd field's rows half a row lower).

## 4. The line handler (V810 asm) — copy this shape

Timer period one line = 91 ticks of CPUclk/15 = 1365 clk. Rules, all measured:
* **Save in low RAM, r0-relative** (`st.w r10, 0x7BC0[r0]`): no stack pointer, no base
  register, and the block shares the DRAM page of the BIOS RAM vector table (0x7FD8).
  What is safe there: [pcfx-low-ram].
* **Read the interrupted code's KING select (`in.h 0x600`) first and write it back
  last**: the main loop may be between a KING register select and its data (KRAM bursts).
* **Port reads before any RAM load** (a load waits behind posted stores; a port read
  does not). Raster counter: `in.h 0x300`, bits 13..5.
* A|B and C|D as one 32-bit word each; register index stepped with `add 1`.
* **No RAM load within 3 clk after a KING write** (waits for the write queue: +8 clk,
  console-measured). Put loads ≥4 clk behind, `nop` if nothing else.
* KING writes are 6 clk, 2-deep queue: 8 OUTs are the floor of the cost.
* Last row: write 0 to timer control (0xF00) to stop; else 3 (ack + go on).

```asm
F7Z = 0x7BC0
floor_tmr_entry:
	st.w	r10, F7Z+0x00[r0]
	st.w	r11, F7Z+0x04[r0]
	in.h	0x600[r0], r11		/* interrupted KING select */
	st.w	r12, F7Z+0x08[r0]
	shl	16, r11			/* keep it in r11's upper half */
	in.h	0x300[r0], r12		/* raster counter */
	movea	0x38, r11, r11		/* register A */
	ld.w	F7Z+0x0C[r0], r10	/* table pointer for this field */
	andi	0x3FE0, r12, r12
	shr	1, r12			/* counter * 16 */
	add	r12, r10
	ld.w	F7Z+0x10[r0], r12	/* pending 0x12 value (first floor line) */
	cmp	r0, r12
	bne	1f
2:	ld.w	0x00[r10], r12		/* A | B */
	out.h	r11, 0x600[r0]
	add	1, r11
	out.h	r12, 0x604[r0]
	shr	16, r12
	out.h	r11, 0x600[r0]
	out.h	r12, 0x604[r0]
	add	1, r11
	nop
	nop
	ld.w	0x04[r10], r12		/* C | D, >= 4 clk after the last KING write */
	out.h	r11, 0x600[r0]
	out.h	r12, 0x604[r0]
	add	1, r11
	shr	16, r12
	nop
	ld.h	0x0E[r10], r10		/* timer ctl: 3 go on, 0 last row */
	out.h	r11, 0x600[r0]
	out.h	r12, 0x604[r0]
	shr	16, r11
	andi	0x7F, r11, r11
	out.h	r11, 0x600[r0]		/* restore the select */
	out.h	r10, 0xF00[r0]		/* timer ack / stop */
	nop
	ld.w	F7Z+0x08[r0], r12
	ld.w	F7Z+0x00[r0], r10
	ld.w	F7Z+0x04[r0], r11
	reti
1:	movea	0x12, r0, r12		/* first floor line: show BG0 from here */
	out.h	r12, 0x600[r0]
	ld.w	F7Z+0x10[r0], r12
	out.h	r12, 0x604[r0]
	st.w	r0, F7Z+0x10[r0]
	br	2b
```
History in FE_game: ten writes/line (~25% of a line) → 4 regs (86) → 3 saved regs (73 clk
emu) → low-RAM block + port reads first (116 → 102 clk with the refitted model) → loads
off the KING queue (a90a0d6). Keep it in a section of its own; the renderer evicts it
from the icache anyway (~178 clk/line real cost incl. acceptance).

## 5. Phasing from the field interrupt (C)

```c
io_h(0xF00, 0);                           /* timer off until this field's floor */
g_f7_cur = table[parity].line;            /* the handler's table */
if (table[parity].first < 240) {
    int c0 = raster(), c, ticks;
    do c = raster(); while (c == c0);     /* wait for a raster EDGE: known phase */
    ticks = (RASTER0 - 1 + first - c) * 91 + 44;   /* first IRQ lands mid-line before the first floor row */
    if (ticks <= 0) ticks = 44;           /* late: floor from the next line, not none */
    g_f7_pw = prio_with_bg0;              /* 0x12 value the first floor line writes */
    io_h(0xF80, ticks); io_h(0xF00, 2); io_h(0xF80, 91); io_h(0xF00, 3);
}
```
`raster()` must use the double read (see [pcfx-frame-timing]). Field interrupt also
re-selects the bank (microprogram, 0x21/0x23 BAT/CG for BG0) if the floor texture is
double-buffered. Check the interrupt cause (`in.h 0x600` bits) before treating a KING
interrupt as the raster one (an ADPCM end taken for it put a dark line across the floor).

## 6. Interaction with the rest of the frame

* The handler steals ~11% of every floor line: budget it in [pcfx-v810-profiling].
* KRAM uploads during floor lines collide with the handler's KING writes; FE_game's
  upload trickle leaves floor lines' horizontal blanks alone and writes freely above the
  floor (BG0 hidden, no fetches from that bank).
* Ruled out (measured): 2 rows per IRQ by spinning to the latch (entry jitter 153–433
  clk); polling from the renderer (~1 triangle per 3 lines).
* Hosting the same `f7_build` on the PC lets a host test sample the table and compare
  with a reference floor render (FE_game keeps C as reference, `-DF7_CHECK` compares the asm).

## Related
[pcfx-frame-timing] (raster double read, vblank) · [pcfx-king-framebuffer] (BG setup) ·
[pcfx-kram-layout] · [pcfx-3d-rasterizer] §8 · [pcfx-freestanding-runtime] (raw IRQ handlers)
