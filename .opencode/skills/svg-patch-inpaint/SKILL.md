---
name: svg-patch-inpaint
description: Restore or hand-draw regions of cel-shaded/anime raster images using supersampled SVG vector overlays rendered via Inkscape, Mitchell downsampling, subtle RGBA blur, tight two-stage multi-rect containment masking (or internal SVG masks), sub-pixel smooth Bezier contour tracing & Hermite bridging, spatial border-profile shading, and iterative visual + band-match verification.
---

# SVG Patch Inpainting & Cel-Shaded Overlays

> [!TIP]
> **Vision mode (recommended when `--mmproj` is loaded):** Call `Read` on `/tmp/grid.png`, `/tmp/ghost.png`, `/tmp/trace.png`, `/tmp/cmp.png`, and `/tmp/diff.png` to visually verify curves, shading, and containment. If running without vision, use the **Text-Only Fallback** below.

Use this skill when replacing blank, damaged, or translucent-masked regions of a raster illustration so the replacement seamlessly matches the surrounding line weight, hex palette, directional cel shading, and undamaged neighbors.

## Tools

Located in `tools/drawing/`:
- `img_inspect.py` — `detect`, `ghost`, `trace`, `grid`, `crop`, `compare`, `diff`, `rotate`, `stats`, `ascii`
- `sample_palette.py` — exact or quantized hex colors + luma ramps from a region
- `svg_patch.py` — Inkscape supersample → ImageMagick Mitchell downsample → optional RGBA blur → alpha-preserving tight mask (`--mask-rects`, `--mask`, or `--feather`) → PNG24 composite
- `seam_blend.py` — optional ink-protected quadratic border falloff blender (`--protect-ink`, `--skip`)

## Workflow

1. **Detect all defect boxes (opaque AND translucent), reveal hidden contours, and trace exact smooth Bézier paths + spatial border colors.**
   Translucent white/off-white censor overlays over colored art are **not** pure white (`>245`) — they appear as bright desaturated rectangles. Always run `detect`, `grid`, `ghost`, and `trace` together:
   ```bash
   python3 tools/drawing/img_inspect.py detect input.png --min-area 200
   python3 tools/drawing/img_inspect.py grid input.png /tmp/grid.png \
     --box PX,PY,PW,PH --step 20 --scale 3
   python3 tools/drawing/img_inspect.py ghost input.png /tmp/ghost.png \
     --box PX,PY,PW,PH --alpha 0.80 --mask-luma 225 --scale 2
   python3 tools/drawing/img_inspect.py trace input.png \
     --box DX,DY,DW,DH --mask-rects "RECT1;RECT2" \
     --patch-origin PX,PY --out-overlay /tmp/trace.png
   ```
   - `detect` prints exact `x,y,w,h` defect rectangles, `est_white_alpha`, and a `--mask-rects` list (filter out tiny false-positive highlights outside the damaged area).
   - `trace` automatically estimates each rect's veil alpha (`--alpha auto`) and outputs:
     1. **All 4 border ink crossings (`C0, C1, ...`)** with exact coordinates, inward tangent vector, **true perpendicular ink width `w`**, darkest ink `#hex`, left/right side colors, `[SPLIT at Ck]` alerts when two sides have strongly different tones/materials, and any `white/gray_region` foreground/background spans.
     2. **Spatial 4-border undamaged color profile** (`top`, `bottom`, `left`, `right` sampled 3 px outside the box in spatial order along each edge, plus `# 2b` border medians for secondary rects in `--mask-rects`) — use this as your exact 2D shading map!
     3. **Ready-to-paste $C^1$-smooth cubic Bézier `<path>` strings** in local patch coordinates (`1×` base px):
        - `traced_*`: sub-pixel traced through translucent veil(s) **and extended seamlessly into the undamaged margins** (including across multiple `--mask-rects`!).
        - `bridge_*`: tangent-matched Hermite cubic Bézier bridges connecting occluded border crossings that share consistent side colors.
     4. **Border specular/highlight crossings (`# 4`)**: exact positions and widths of thin bright highlight ribbons entering/exiting the undamaged borders (or `none`).
   - Open `/tmp/grid.png`, `/tmp/ghost.png`, and `/tmp/trace.png` with `Read` to confirm every contour (`green` = traced, `cyan` = Hermite bridge, `yellow` = inward tangent) and secondary silhouette.
   - If the subject is tilted, inspect it upright with `img_inspect.py rotate`.

2. **Sample exact region colors from undamaged exterior strips (never from inside an overlay).**
   Use `trace`'s **Spatial 4-border color profile** as your primary color map (supplementing with `sample_palette.py` on specific undamaged regions outside the defect when needed). Identify:
   - Every distinct region separated by a `traced_*` or `bridge_*` contour (e.g., upper lit plane vs lower shaded plane, body vs clothing/background).
   - The exact hex gradient across **each** region (e.g., upper-border shadow hex → mid-region fill hex → lower-border hex → edge rim-shadow hex).
   - Exact colors of any `white/gray_region` or secondary object entering a border, including its interior shadow folds/stripes.
   - Avoid pure `#000000` or `#ffffff` unless actually present in the undamaged border pixels.

3. **Author the SVG patch (`/tmp/patch.svg`) with exact geometry and scale-normalized craft.**
   - **Canvas & coordinates:** set `viewBox="0 0 W H"` matching `--size W,H` (`1×` base image pixels) so local coordinates from `trace` paste directly without scaling errors (`svg_patch.py` warns on aspect mismatch).
   - **Tilted anatomy/objects:** draw in upright local coordinates inside `<g transform="translate(cx cy) rotate(deg)">` or `<g transform="matrix(...)">`.
   - **Exact smooth contours:** paste `traced_*` and `bridge_*` `<path>` definitions **verbatim** into `<defs>`!
     - **Never** re-digitize or approximate a traced S-curve with hand-picked polylines or straight chords (even a 2–3 px shift creates kinks and erases the real contour!).
     - **Never** split one continuous line crossing two nearby defect boxes into separate disconnected paths — keep one unbroken smooth path spanning all boxes and margins.
   - **Layer order (back to front — organic cel-shading planes, NO rough `<rect>` hacks):**
     1. **Secondary foreground/background base** (if any `white/gray_region` or contrasting material enters a border): fill the outer region with its sampled border hexes and curved/angled shadow folds bounded cleanly by `bridge_*` / `traced_*`.
     2. **Main shaded body region (closed shape bounded by `bridge_*` and outer edges):** fill with a multi-stop `gradientUnits="userSpaceOnUse"` directional `linearGradient` aligned to **`[SHADING VECTOR]`** from `trace` (exact lightest `(x1,y1)` → midtone → darkest `(x2,y2)` border progression — verify the vector points in the true light-to-shadow direction, NOT 90° rotated!). Keep each region's gradient stops strictly from **its own side** of any dividing contour (use `[SHADING VECTOR OTHER SIDE]` separately for the opposite plane — never bleed dark shadow stops into a pale lit plane!). Add a soft curved edge/rim-shadow band along any shaded outer silhouette matching the border hexes next to `C1`/`C2`.
     3. **Broad curved directional cel-shadow plane** (along the shadowed side of a dividing crease/contour): draw one **broad, sweeping closed curved `<path>`** extending organically into the shadowed body (NOT a thin `8–10 px` stroked stripe!), with `<filter id="soft"><feGaussianBlur stdDeviation="1.6–2.2"/></filter>`, filled at near-full opacity (`0.85–1.0`) with a gradient from the darkest shadow hex sampled adjacent to the contour fading smoothly (`stop-opacity="0"` at the far edge!) into the body midtone — **NEVER** leave a hard opaque shadow step in the middle of open skin, and **NEVER** use tiny isolated `<ellipse>` blobs or axis-aligned `<rect>` strips!
     4. **Opposite lit plane of each dividing contour:** a **closed** `<path>` reusing the **exact** `traced_*` curve + canvas top/side boundary (`V0 H0 Z` etc.), filled with its own `linearGradient` matching **only** `[SHADING VECTOR OTHER SIDE]` / the pale border hexes on that side — locking the tonal split directly onto the ink line with zero gap and zero bleed!
     5. **Subtle specular / wet highlights** (only where `# 4` or surrounding undamaged art shows them):
        - To place a rim/wet glint hugging a traced contour, reuse `<use href="#traced_1" transform="translate(0,-3)" ...>` (or parallel-offset the exact traced curve) — **NEVER** hand-type a rough straight diagonal path that crosses over the ink line!
        - For freeform specular ribbons: keep every closed highlight path **ultra-thin (`1.5–3.5 px` peak thickness between upper & lower edges, NEVER `8–15 px` thick white bars!)**, curved organically, tapered to fine points at both ends, **pure fill with NO dark/colored stroke outlines**, rendered in two passes via `<use>` — soft glow (`stdDeviation="2.5–3.2"`) underneath a crisp bright fill (`#fffdfb`). Connect naturally to `# 4` border highlight crossings; if a small box has no highlight crossings, leave it clean!
     6. **Top ink contours (rim-lit if surrounding cel art has warm crease halos):** draw each `<path>` from `<defs>` twice via `<use>` — blurred **adjacent surface midtone** under-stroke (`stroke-width ≈ 2.2 × measured_w`, `stdDeviation="1.4"`, `fill="none"`, e.g. warm midtone along a skin crease — **NEVER** use the dark ink `#hex` for the blurred under-stroke, which makes silhouettes look bloated and fuzzy!) beneath the crisp dark ink line (`stroke-width = measured_w` from `trace`, `stroke = sampled ink hex`, `stroke-linecap="round"`, `fill="none"`). Draw ink **LAST** (on top of all shading and highlights — never paint a wash `<rect>` over highlights or ink!).
   - **Scale-normalization rule:** the blur sigmas (`1.4–3.5`) and `measured_w` above assume `1×` base pixel `viewBox="0 0 W H"`. If you intentionally author a `k×` scaled `viewBox`, multiply every `stroke-width` and `stdDeviation` by `k`.
   - **Cross-version `<use>` compatibility:** include both `href="#id"` and `xmlns:xlink="http://www.w3.org/1999/xlink" xlink:href="#id"`.
   - **Internal SVG `<mask>` option:** when a patch needs directional soft fade without rectangular edges, author SVG `<mask>` gradients inside `<defs>` — `svg_patch.py` preserves and multiplies internal SVG alpha automatically.

4. **Render supersampled and composite with a tight containment mask.**
   - **Recommended for one or more rectangular defects inside a larger patch:**
     ```bash
     python3 tools/drawing/svg_patch.py /tmp/patch.svg input.png output.png \
       --pos PX,PY --size PW,PH --supersample 4 --blur 0.32 \
       --mask-rects "DX1,DY1,DW1,DH1;DX2,DY2,DW2,DH2"
     ```
     By default `--mask-rects` uses a **tight two-stage containment mask with outside-ink protection** (`--mask-pad 3 --mask-inner-blur 3.0 --mask-outer-blur 1.2 --mask-radius 5 --protect-outside-ink 125`) that keeps every undamaged pixel outside the defect rectangles + narrow soft feather completely untouched and prevents feather bleed from erasing undamaged dark ink contours. Do **not** expand `--mask-pad` to `12+` px unless the defect itself has a wide soft halo.
   - **Alternative masks:** custom grayscale mask PNG (`--mask /tmp/mask.png`) or single-rect feather (`--feather 6..10`).
   - **Supersampling scale:**
     - Small/intricate detail (`< 220 px`): `--supersample 8`
     - Medium/large patch (`200–500 px`): `--supersample 4`
     - Crisp pixel-art match: `--supersample 2 --blur 0`
   - Use `--blur 0.28..0.32` (with Mitchell filter) for painted/cel-shaded art; `--blur 0` for sharp pixel-art.

5. **Optional ink-protected seam cleanup (only if a visible rectangular edge step remains).**
   ```bash
   python3 tools/drawing/seam_blend.py output.png output.png \
     --box DX,DY,DW,DH --left 6 --right 6 --top 6 --bottom 6 --protect-ink 65
   ```
   Pass `--skip "side:lo-hi;..."` if an ink crossing needs explicit exclusion.

6. **Verify visually AND numerically with `compare`, `diff`, and `stats --before` (`band_match` + contour checks).**
   ```bash
   python3 tools/drawing/img_inspect.py compare input.png output.png /tmp/cmp.png \
     --box PX-20,PY-20,PW+40,PH+40 --scale 2
   python3 tools/drawing/img_inspect.py diff input.png output.png /tmp/diff.png \
     --gain 6 --allow-box AX,AY,AW,AH
   python3 tools/drawing/img_inspect.py stats output.png --before input.png --box DX,DY,DW,DH
   ```
   Inspect `/tmp/cmp.png`, `/tmp/diff.png`, and the `stats` output on **every** defect rect:
   - **Zero contour erasure or broken crossings:** confirm `contour_entry: OK` and `contour_outside: OK`. If any crossing is flagged `[CONTOUR BROKEN/ERASED!]`, make sure you drew the corresponding `traced_*` / `bridge_*` path verbatim at full darkness!
   - **Confirm tight containment:** `/tmp/diff.png` shows changes tightly confined to the defect rectangles + narrow feather halo.
   - **Check `stats` `band_match` (`2..6 px` interior vs exterior along L/M/R and T/M/B):**
     - Feathered borders make 1-pixel `1px_step` look small even when interior shading is 20–40 RGB levels too pale or too dark!
     - If **any** non-`[ink_split]` border segment reports `[TOO PALE]`, `[TOO DARK]`, `[COLOR DRIFT]`, or `d > 10.0`, adjust the corresponding region's **actual `linearGradient` / curved shadow `<path>`** directly toward the exterior `#hex` shown in `band_match` and re-render! (**NEVER** slap an axis-aligned `<rect>` strip over the border to patch a `band_match` error!)
   - Confirm in `/tmp/cmp.png` that every line is silky smooth with zero kinks/double-lines, zero rectangular box outline ghosting, and delicate organic highlights.

## Text-Only Fallback (No Vision / No `--mmproj`)

1. Run `img_inspect.py detect` to get exact defect rect bounds.
2. Run `img_inspect.py trace --box ... --mask-rects ... --patch-origin ...` — use its exact printed cubic Bézier `<path>` strings, measured `w` and ink `#hex`, `[SPLIT]` alerts, spatial 4-border color profile, and `# 4` border highlight crossings.
3. Inspect overall layout with `img_inspect.py ascii` on the crop and `/tmp/ghost.png`.
4. After compositing, verify every defect rect with `img_inspect.py stats --before input.png` — iterate until `contour_entry: OK`, `contour_outside: OK`, and `band_match` clears all `[TOO PALE]`/`[TOO DARK]`/`[COLOR DRIFT]` alerts.

## Pitfalls
- **Never paint a single pale base fill across both sides of a shading contour** — always close separate contour-bounded regions matching each side's hexes from `trace`'s spatial 4-border profile.
- **Never fix `band_match` drift with an axis-aligned `<rect>` wash strip** — it leaves a visible horizontal/vertical bar across the artwork; edit the actual region gradient or curved shadow polygon instead.
- **Never draw outlined cartoon droplets or straight horizontal white bars for wet/specular highlights** — use thin, curved, tapered pure-fill shapes connecting real border highlight crossings.
- **Never re-digitize `traced_*` / `bridge_*` curves by hand** — paste them verbatim so contours never shift by 2–4 px or lose crossings.
- **Never copy 2×-scaled stroke widths or `stdDeviation` blur values into a 1× `viewBox`** — always use the measured ink width from `trace` and scale blurs to your `viewBox` units.
- **Never use dark ink `#hex` for the blurred `2.2×` under-stroke** — it bloats and blurs crisp silhouettes; use only a light/warm adjacent surface midtone for soft rim-lit halos, or omit the under-stroke on hard outer edges.
- **Never copy gradient stops from the opposite side of a dividing contour** — match each closed region strictly to its own `[SHADING VECTOR]` / `[SHADING VECTOR OTHER SIDE]` anchors.
- **Never over-pad `--mask-rects` (`--mask-pad 12+`)** — tight `--mask-pad 3` + outside-ink protection preserves undamaged neighboring ink lines and silhouettes.
- Always write PNG24 (`svg_patch.py` enforces `-depth 8 PNG24:`).
