---
name: pixel-warp-blend
description: Shift, nudge, or reposition features inside a raster image with sub-pixel bilinear sampling, linear-background-subtraction residual shifts, and contour-tracking ink guards via raw RGB pipes, then blend rectangular patch borders smoothly with automatic ink protection.
---

# Sub-Pixel Region Warping & Seam Blending

Use this skill when a feature or detail is already well-drawn but slightly misaligned (by a few pixels), or when a rectangular patch leaves faint horizontal/vertical seams along its edges.

## Tools

- `tools/drawing/region_shift.mjs` — raw 8-bit RGB warp (`--mode warp`), contour-tracking ink guard (`--track-ink`), and linear-background-subtraction residual shift (`--mode residual`)
- `tools/drawing/seam_blend.py` — quadratic edge-pixel pull blending with `--protect-ink` and `--skip` contour intervals
- `tools/drawing/img_inspect.py` — `grid`, `compare`, `diff`

## Workflow 1: Sub-Pixel Bilinear Warp (with Optional Contour-Tracking Ink Guard)

1. **Determine image dimensions and target box.**
   ```bash
   identify -format "%w %h\n" input.png
   python3 tools/drawing/img_inspect.py grid input.png /tmp/grid.png --box X,Y,W,H --step 10 --scale 4
   ```

2. **Pipe to raw RGB, warp, and convert back.**
   ```bash
   magick input.png -depth 8 rgb:/tmp/in.rgb
   node tools/drawing/region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
     --w IMG_W --h IMG_H --box X,Y,BW,BH --dx 12 --dy 0 --feather 10
   magick -size IMG_WxIMG_H -depth 8 rgb:/tmp/out.rgb output.png
   ```
   Positive `--dx` moves content right; positive `--dy` moves content down.

3. **Protect an adjacent slanted ink contour:**
   When shifting content next to a curved or diagonal black outline, pass `--track-ink X0,Y0,SLOPE` (where expected contour `x = round(X0 + SLOPE * (y - Y0))`). For each row, `region_shift.mjs` scans `expected_x ± ink-search` (default `6 px`) for the darkest pixel `line` and gates weight with `smooth((x - line - ink_pad) / 3)` (default `ink_pad = 2`) so the outline itself is never smeared or doubled:
   ```bash
   node tools/drawing/region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
     --w 1280 --h 1600 --box 390,1112,151,122 --dx 34 \
     --track-ink 380,1125,0.814 --ink-search 6 --ink-pad 2
   ```

## Workflow 2: Linear-Background-Subtraction Residual Shift

When nudging a small dark/bright surface detail across a smooth shading gradient, do **not** copy the whole box blindly (which drags the background gradient with it). Use `--mode residual` to sample left/right border colors `base(x)`, extract only the residual `d = w * (orig(x) - base(x))`, subtract `d` from the source, and add `+d` at `(x + dx, y + dy)`:
```bash
node tools/drawing/region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
  --w 1280 --h 800 --box 429,775,24,25 --dx 12 --dy 0 --feather 5 --mode residual
```

## Workflow 3: Ink-Protected Seam Blending

When a composite leaves a subtle step at the edges of `X,Y,BW,BH`, keep perpendicular ink lines sharp by combining `--protect-ink` (default luma threshold `65`, margin `1 px`) and/or explicit `--skip` local coordinate ranges:
```bash
python3 tools/drawing/seam_blend.py input.png output.png \
  --box 635,1239,72,76 --left 10 --right 14 --top 3 --bottom 17 \
  --protect-ink 65 --skip "bottom:21-39;left:8-12;right:6-15"
```
Set any side width to `0` to leave that edge completely untouched. Pass `--protect-ink 0` only on pure gradient patches with no ink lines.

## Verification

```bash
python3 tools/drawing/img_inspect.py compare input.png output.png /tmp/cmp.png \
  --box X-20,Y-20,BW+40,BH+40 --scale 3
python3 tools/drawing/img_inspect.py diff input.png output.png /tmp/diff.png --gain 6
```
Open `/tmp/cmp.png` and `/tmp/diff.png` with `Read` to confirm alignment, crisp outlines, and zero tearing or seams.

## Pitfalls
- Always verify `IMG_W` and `IMG_H` with `identify`; raw RGB has no header.
- Keep `--feather` at least `1/4` of the smallest box dimension to avoid pinching or tearing lineart.
- Do not use `--dx`/`--dy` shifts larger than ~30% of box width without enlarging the box or cleaning stretched edges.
- Never run `seam_blend.py` with `--protect-ink 0` across a black outline — it blurs the contour into the patch border.
