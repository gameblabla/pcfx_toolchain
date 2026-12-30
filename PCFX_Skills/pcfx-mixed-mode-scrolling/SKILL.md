---
name: pcfx-mixed-mode-scrolling
description: Scroll a 480i picture made of KING and VDC dots together (7 MHz, 1024-tick grid, the "427x480i" mode) without shimmer - the four KING phases, the rule that every KING colour change lies behind an opaque VDC dot, per-field scroll and sprites, raster-split bands, the KRAM map, and an offline solver/checker (phase_mix.py). Use when mixed-mode scenery scrolls, when edges change width or dots blink while the view moves (often seen on a console only), when sprites slide against the scenery, or before writing a tile converter for mixed mode. Still pictures need only pcfx-mixed-mode-graphics Recipe E.
---

# Scrolling mixed KING + VDC scenery

A still picture and a scrolling one need **different art**. `examples/1024x480_example` is a
valid model for stills: its encoder may put any colour at any of the grid's places. Scroll that
art and it shimmers. This skill is what scrolling adds.

What each statement rests on: **[console]** seen on a real PC-FX, **[emu]** measured in pcfxemu
only, **[offline]** computed from the art.

## 1. The grid

| | ticks a dot | dots a line |
|---|---|---|
| VDC backgrounds and sprites (7 MHz) | 3 | 341 |
| KING backgrounds, RAINBOW | 4 | 256 |

In each 12 ticks the picture can change at 0 3 4 6 8 9 only: 512 uneven places a line, not 1024.
Sprites lie on the VDC's grid and other KING layers on KING's, so no other layer adds places.

**The origin.** With the 7 MHz timing of `vdc_init_7MHz()`, VDC dot `v` begins at tick
`3v - 18`: the VDCs start 6 dots left of KING's dot 0. Take that out once, as whole dots: VDC
scroll = `x - 6` for a view at `x`, or `VDC_ORIGIN = -18` in a still's encoder. Other
HSR/HDR values have another origin. **[console]** Beyond that there is nothing to correct: a
phase test disc showed KING within 0.01 tick of where pcfxemu has it, in every phase
(composite captures, 2026-12-27). Do not add a further "+18" or a 1-2 tick fudge.

## 2. Four phases

The view moves by whole VDC dots (3 ticks), KING by 4. So keep four KING pictures, each 1 tick
further: dot `k` of phase `p` covers world ticks `4k + p .. 4k + p + 3`. For a view at `x` VDC dots:

```c
p      = 3 * x & 3;                       /* which picture */
king_x = (3 * x - p) / 4 & 255;           /* its scroll    */
vdc_x  = (x - 6) & 511;                   /* map 64 cells wide */
```

- One 256x256 8bpp picture is 0x8000 words. Four phases x two fields **fill one KRAM page**.
  ADPCM, CD bounce buffer and RAINBOW go to the other page.
- Put even phases in one KRAM bank (below word 0x20000), odd phases in the other, and move the four CG
  fetches with the phase: microprogram slots 0..7 read the lower bank, 8..15 the upper. The CPU then
  mostly writes to the bank that is not being fetched. Change the microprogram in blanking, stopped:

```c
static void king_fetch(int bank)          /* CG_0..CG_3 at slots bank * 8 + 0..3, the others NOP */
{
    king_disable_microprogram();
    king_write_microprogram(micro[bank], 0, 16);
    king_enable_microprogram();
}
/* in vertical blanking, for the field f = tetsu_get_field() & 1 about to be shown */
if (bank != (int)(p & 1)) king_fetch(bank = (int)(p & 1));
king_set_bat_cg_addr(KING_BG0, 0, picture[p][f] >> 10);
king_set_bat_cg_addr(KING_BG0SUB, 0, picture[p][f] >> 10);
king_set_scroll(KING_BG0, (s16)king_x, (s16)(y & 255));
vdc_set_scroll(VDC0, (u16)vdc_x, (u16)((y + (f ? 256 : 0)) & 511));
```

- KING's picture is exactly one screen wide and wraps. At odd phases its leftmost dot is stale
  (overscan). A column that comes in on one side overwrites the other side of the *same* picture,
  so an update must wait until that picture's last field has been shown.
- **No parallax between KING and that VDC layer**: they are one picture. Distance comes from another
  plane (RAINBOW behind, the second VDC in front) or from bands (§5).

## 3. The rule that stops the shimmer

**[console]** The fault: while the view scrolled, a pillar's dark edge grew and shrank and single
ground dots came and went. Standing still it looked perfect. Each phase had been resampled by itself, so
each colour edge drawn by KING moved by up to 3 ticks from one phase to the next.

**Every change of KING's colour must lie behind an opaque VDC dot.** One dot (3 ticks) is wide enough.
Put differently: two clear VDC dots side by side have the same KING colour behind them.

- It holds **across cell borders**: KING's last dot of a cell reaches 0 to 3 ticks into the next one.
  A cell is right only together with the cells that can stand to its right in the map, at the map's
  edges, and where tiles are replaced at run time (doors, water, destroyed blocks).
- "Clear over nothing" is a KING colour too (index 0, the plane behind shows).
- What it costs: detail finer than a VDC dot. That detail was what wobbled. In one set of maps the mean
  error for each VDC dot fell in every map after the change **[offline]**.

It is solved exactly, line by line, by dynamic programming over the states *VDC dot shown* and *KING colour c*.
`phase_mix.py` next to this file has it:

```python
from phase_mix import solve, phases, differing
choice, error = solve(cost_vdc, cost_king)   # per VDC dot; costs in the colours the console shows
pictures = phases(choice)                    # KING's four pictures, or an error where the rule is broken
assert differing(choice, pictures) == 0
```

For a tile set, `solve_cells` solves each cell with its neighbours' touching dots given, goes over all cells until nothing
changes, and weights neighbours by how often the map has them so:

```python
from phase_mix import solve_cells, cell_phases, cells_differing
choice, reach = solve_cells(cost_vdc, cost_king, pairs, plain_left, clear_right)
pictures = cell_phases(choice, reach)        # [cells, 4 phases, rows, 6]; reach: KING's last dot, in the next cell
assert not cells_differing(choice, pictures, all_pairs)
```

- `pairs` must have **every** two cells that can stand side by side: the maps, a tile beside itself where an edge is repeated,
  the drawn margins outside a room, tiles replaced at run time (and the variants that take their place), logged pairs.
- `plain_left`: cells that can stand right of one KING draws nothing in (animated tiles, VDC-only tiles).
  Their first dot must be the VDC's. `clear_right`: cells left of open sky.
- KING writes cost time: add a small constant to `cost_king`, so that it is used only where it gains something.

 Fit the cell's 15 VDC colours to the
dots the VDC really shows, then solve again; alternate, keep the best. Store four KING pictures a cell.

**Check the whole map, not the tiles**, and check the packed file, decoded again, not the solver's arrays. Compose every map row tick by tick in all four phases and count the
ticks that differ from phase 0. The goal is **0**. Known values: 2.6% to 39% in art that visibly shimmered,
0 after. Also log the cell pairs of the running game, for pairs that no map file has.
**[console]** Both the fault and the fix: with art made by this rule the shimmer is gone on a real PC-FX (confirmed 2026-12-28).
In pcfxemu the changing ticks of the ground went from ~5% to under 0.3%.

The emulator's `--vdc-phase` moves the VDCs by whole dots, so it cannot test a 1 or 2 tick error. Do that offline.

## 4. Fields

At 480i each field is its own moment. Every item here was a visible fault once.

- `tetsu_get_field()` 0 shows the **even** rows of the 480 (0, 2, ..), 1 the odd ones. Swapped, a picture looks almost right but
  jagged: compare a screenshot with the source, as it is and with the rows of each pair exchanged.
- Scroll, KING picture, VDC map half and sprite list of a field belong to **the same moment**. Each field has
  its own scroll and its own 240 lines.
- A SATB transfer shows one field late: write the list for the next field, and place its sprites by
  the scroll **that list** is made for. Using the newest camera makes sprites slide against the ground.
- A view prepared for the other field's parity shows the scenery half a line off. When a step is late, the field
  interrupt still turns the fields: show the last moment with the *other* field's lines.
- With 64 map rows, 32 for each field, a VDC row index wraps with `& 63` and a field's with `& 31`. Mixing them up
  shows only after some vertical scrolling.
- Vertical scroll by an odd number of picture lines a field shows both fields the same lines of the art:
  detail halves while moving. That is interlace, not a bug.
- Any difference between even and odd lines flickers at 30 Hz. Keep the sky and text the same in both (pcfx-frame-timing §8).
- Arm RAINBOW first in the field's turn, before the longer writes.
- 4/3 dot a field is shown as 1, 1, 2. Smooth speeds are whole VDC dots a field.

## 5. Bands with their own scroll

A raster interrupt can change KING's x and the VDC's BXR on the way down (a floor or a sky band at another speed).
**[emu]**, not yet run on a console.

- One phase picture is on show for the whole field, so a band may differ from the first one only by **whole KING dots
  that are also whole VDC dots: steps of 4 VDC dots**.
- Set the interrupt for the line above the band, write three registers (KING x, BXR, BXR of the second VDC), no more.
- Do not write BYR there: a VDC counts its lines anew from that write.

## 6. Cost

**[emu]**, lines of a 262.5 line field, whole-screen scenery:

| | mean | worst |
|---|---|---|
| scroll by 1 dot a field | 12.5 | 19 |
| the same and 64 sprites | 18 | 25 |
| all VDC patterns sent again | 131 | 139 |

A burst of changed cells (a door, an explosion in the tiles) reached ~500 lines, 3-6 fields. Spread it, or have it
drawn before it is shown. The VDC's real limit is 16 sprite units of 16 dots on a line for each chip.
A change of KING's dots costs four pictures: give animated tiles to the VDC alone.

## 7. Stills in a scrolling game

Title, portraits and cutscenes do not follow §3. Fit each group of 12 ticks as a whole, with its neighbours: all 16 masks of
four VDC dots, least squares against the source both as it is and slightly blurred. Do not dither chroma. Put the font on whole
VDC dots: strokes of 2 ticks get lost. Send a still in bands of 16 rows, KING then VDC, or go through black, since half
old and half new layers show as noise.

## Checklist

1. `differing` is 0 over every map row, neighbours included, and over pairs logged from the running game.
2. The check **fails** on art made for stills (`python3 phase_mix.py` shows it does).
3. Emulator: step the view 1 VDC dot a field through 4 dots, shift the pictures back, compare the ground.
4. Console: a slow scroll past a vertical dark edge. It must keep its width.

## Related

[pcfx-mixed-mode-graphics] (recipes, priorities, the grid for stills) · [pcfx-port-pc98] · [pcfx-kram-layout] ·
[pcfx-vdc-tiles-sprites] · [pcfx-frame-timing] · [pcfx-yuv-palette] (which colours to count errors in) · [pcfx-low-ram].
