---
name: procedural-atmosphere
description: Paint natural multi-octave mist/steam/fog, remove flat artifacts via Telea inpainting, and render anti-aliased water/rain streaks and nozzle spray droplets while stopping at dark/warm foreground silhouettes and adding anti-banding grain using the compiled C++/OpenCV atmosphere_paint utility.
---

# Procedural Atmosphere, Mist & Water Streaks

Use this skill for soft stochastic phenomena (steam, mist, fog, shower spray, rain streaks) where hand-authored SVG paths look stiff or artificial.

## Tool

`tools/drawing/atmosphere_paint` (build with `make -C tools`).

## Workflow

1. **Inspect the region and find its bounding box.**
   ```bash
   python3 tools/drawing/img_inspect.py grid input.png /tmp/grid.png --box X,Y,W,H --step 40 --scale 2
   python3 tools/drawing/sample_palette.py input.png --box X,Y,W,H --colors 8
   ```

2. **Run `atmosphere_paint`.**
   - **Mist / steam behind foreground subject (column stop + anti-banding grain + soft warm fade):**
     ```bash
     ./tools/drawing/atmosphere_paint input.png output.png \
       --mode mist --box X,Y,W,H --color 250,248,235 \
       --strength 0.45 --feather 24 --stop-dark 65 --grain 0.75 \
       --preserve-warm 1 --warm-thresh 12 --warm-soft 43 --seed 243
     ```
   - **Water / rain streaks + nozzle micro-spray:**
     ```bash
     ./tools/drawing/atmosphere_paint input.png output.png \
       --mode rain --box X,Y,W,H --streams 22 --drift 0.14 --spray 1200 \
       --color 255,255,255 --preserve-warm 1 --warm-thresh 5 --seed 239
     ```
   - **Combined mist + streaks + bright-artifact Telea inpainting:**
     ```bash
     ./tools/drawing/atmosphere_paint input.png output.png \
       --mode both --box X,Y,W,H --streams 24 --drift 0.12 --spray 1500 \
       --strength 0.35 --grain 0.75 --inpaint-luma 220 \
       --preserve-warm 1 --warm-thresh 8 --warm-soft 30 --seed 239
     ```

3. **Verify before/after.**
   ```bash
   python3 tools/drawing/img_inspect.py compare input.png output.png /tmp/cmp.png --box X,Y,W,H --scale 2
   python3 tools/drawing/img_inspect.py diff input.png output.png /tmp/diff.png --gain 6 --allow-box X,Y,W,H
   ```
   Open `/tmp/cmp.png` with `Read` (when vision/`--mmproj` is enabled) to verify density, softness, anti-banding texture, and warm-tone preservation.

## How It Works
- Builds 6-octave Gaussian value noise (`k ∈ {64,32,16,8,4,2}`) upsampled with bicubic interpolation.
- `--inpaint-luma T` marks pixels with luma ≥ `T` inside `--box` (skipping warm pixels when `--preserve-warm 1`) and fills them with `cv::inpaint(..., INPAINT_TELEA)`.
- Mist bands are sine-wave modulated (`10*sin(x*0.023)`) and perturbed by noise to break up straight horizontal edges; `--grain 0.75` adds faint Gaussian grain to eliminate 8-bit gradient banding on PC-FX / retro backgrounds.
- `--stop-dark B` scans column-wise `y` downward and breaks out as soon as a dark outline (`B < stop_dark`) or warm foreground pixel (`R > B + warm_thresh`) is hit, so steam falling from above never bleeds over or behind a character.
- Capsule strokes compute signed distance to each segment with anti-aliased falloff and a soft glow pass; `--spray N` scatters micro-droplets clustered near the top nozzle area.
- `--preserve-warm 1` protects foreground warm/skin tones (`R > B + warm_thresh`). Adding `--warm-soft S` (e.g., `43`, from `fill24.cpp`) blends the warm boundary smoothly via `smoothstep` instead of a hard stair-step mask.

## Pitfalls
- Change `--seed` to explore different organic layouts without altering parameters.
- If mist washes out dark background lines, lower `--strength` to `0.20–0.35` or raise `--stop-dark` (e.g. `65`).
- On very small regions (< 64px), use `--feather 8..12`.
- Use `--warm-soft 30..43` whenever mist crosses soft peach/skin anti-aliased edges; hard preservation (`--warm-soft 0`) is only for crisp un-antialiased pixels.
