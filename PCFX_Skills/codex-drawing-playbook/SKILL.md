---
name: codex-drawing-playbook
description: Master orchestrator reproducing an iterative, high-precision offline graphics-restoration workflow (route to the right offline tool, detect opaque AND translucent overlays, extract sub-pixel smooth Bezier contours and border tangents, shade each region from spatial 4-border color profiles, apply supersampled SVG/procedural/warp/cutout/video techniques with tight containment masks, and iterate via zoomed visual Read + strict diff and interior-vs-exterior color-drift verification).
---

# Iterative Graphics Drawing & Restoration Playbook

Follow this playbook to produce clean, artifact-free graphics restorations with minimal errors and minimal wasted turns.

## 1. Route Immediately to the Right Skill & Tool

| Task | Skill | Primary Tool |
| --- | --- | --- |
| Replace a blank/damaged/translucent-masked region with matching cel-shaded art & lineart | `PCFX_Skills/svg-patch-inpaint/SKILL.md` | `tools/drawing/svg_patch.py` |
| Paint mist, steam, fog, water/rain streaks, or Telea-inpaint flat bright noise | `PCFX_Skills/procedural-atmosphere/SKILL.md` | `tools/drawing/atmosphere_paint` |
| Nudge/shift an existing feature by pixels or smooth rectangular patch seams | `PCFX_Skills/pixel-warp-blend/SKILL.md` | `tools/drawing/region_shift.mjs`, `tools/drawing/seam_blend.py` |
| Cut a sprite/character out of a flat/indexed background or build a layered banner | `PCFX_Skills/sprite-cutout-compose/SKILL.md` | `tools/drawing/cutout_compose.py` |
| Losslessly trim video or propagate a restored keyframe across moving video | `PCFX_Skills/video-optical-restore/SKILL.md` | `tools/drawing/video_restore.py` |

## 2. Core Restoration Discipline (Minimize Errors & Turns)

1. **Locate ALL defect rectangles programmatically first — including translucent off-white overlays.**
   - Pure-white thresholding (`>245`) misses translucent censor/veil boxes over colored art (which look bright and desaturated rather than pure `#ffffff`).
   - Run **one** batched shell call to detect opaque & translucent overlay rectangles, grid **only** the tight padded crop (`union_box` + `40 px` padding), reveal hidden ghost contours, and run `img_inspect.py trace`:
     ```bash
     python3 tools/drawing/img_inspect.py detect input.png --min-area 200
     python3 tools/drawing/img_inspect.py grid input.png /tmp/grid.png --box PX,PY,PW,PH --step 20 --scale 3
     python3 tools/drawing/img_inspect.py ghost input.png /tmp/ghost.png --box PX,PY,PW,PH --alpha 0.80 --mask-luma 225 --scale 2
     python3 tools/drawing/img_inspect.py trace input.png --box DX,DY,DW,DH \
       --mask-rects "RECT1;RECT2" --patch-origin PX,PY --out-overlay /tmp/trace.png
     ```
   - Never run `img_inspect.py grid` on an entire high-res image — always crop tightly around the defect cluster.
   - Open `/tmp/grid.png`, `/tmp/ghost.png`, and `/tmp/trace.png` with `Read`.
   - **`trace` prints four critical geometric/color inputs — USE THEM DIRECTLY:**
     1. **Border crossings (`C0, C1, ...`)** with exact coordinates, inward tangent direction, true perpendicular ink stroke width (`w=...px`), darkest ink `#hex`, left/right side colors, and `[SPLIT at Ck]` alerts whenever a contour separates strongly contrasting lighting/material planes.
     2. **Spatial 4-border undamaged color profile** (`top`, `bottom`, `left`, `right` in spatial order along each edge, plus `# 2b` medians for every secondary rect in `--mask-rects`).
     3. **Ready-to-paste $C^1$-smooth cubic Bézier SVG `<path>` elements:** `traced_*` (sub-pixel traced through translucent veils AND extended into undamaged margins across multi-box clusters) and `bridge_*` (tangent-matched Hermite cubic Bézier bridges for occluded contour pairs).
     4. **Border specular/highlight crossings (`# 4`):** exact entry/exit positions and thin widths of real bright highlight ribbons on undamaged borders (so you connect genuine highlights organically and never invent fake streaks/droplets where none cross).
   - **Never re-digitize or eyeball curved contours, and never split one continuous line across multiple defect boxes into disconnected paths.** Copy `traced_*` and `bridge_*` verbatim into `<defs>`, and draw every separate material layer bounded by its contour rather than painting one fill straight across it.

2. **Shade each region organically as closed contour-bounded planes (never rough hacks).**
   - **Closed contour-bounded region fills:** an ink contour usually separates two different lighting/material planes (flagged by `[SPLIT at Ck]` in `trace`). Split your SVG into separate **closed** `<path>` regions that reuse the exact `traced_*` / `bridge_*` curve along their shared boundary so light/shadow and foreground/background splits lock onto the ink line with zero gap.
   - **Organic cel shading (no `<rect>` washes or isolated ovals):** shade each region with a multi-stop `gradientUnits="userSpaceOnUse"` directional `linearGradient` spanning that region's full border-to-border hex progression, layered with broad, curved cel-shadow `<path>` shapes (`feGaussianBlur stdDeviation="1.5–2.2"`) matching the darkest adjacent border hexes. **Never** fix a color mismatch by slapping an axis-aligned `<rect>` strip across a box edge, and never approximate a sweeping directional shadow with tiny isolated `<ellipse>` blobs.
   - **Scale-normalized SVG metrics:** keep `viewBox="0 0 W H"` matching `--size W,H` (`1×` base pixels):
     - Use the exact measured ink width (`w`) and `#hex` from `trace` (do not guess heavy strokes or pure `#000000` unless sampled).
     - For soft rim-lit cel-art creases: draw the contour twice via `<use>` — a blurred **adjacent surface midtone** under-stroke (`stroke-width ≈ 2.2 × w`, `feGaussianBlur stdDeviation="1.4"`) beneath the crisp dark ink line (`stroke-width = w`). **Never** use the dark ink `#hex` for the blurred under-stroke (it bloats and smears silhouettes).
     - Specular / wet highlights: match the surrounding artwork's delicacy and `# 4` border crossings — thin, organic, curved, tapered **pure-fill** shapes (`M..C..Q..Z`, `~1.5–3.5 px` peak width, **NO dark/colored stroke outlines**, NOT straight horizontal bars or cartoon raindrops), layered with a subtle glow pass (`stdDeviation="2.5–3.5"`) under a crisp bright fill (`#fffdfb`). If a defect box has no highlight crossings on its borders, do NOT invent one inside it.
     - If your SVG `viewBox` is scaled `k×` larger than `--size W,H`, multiply every stroke width and `stdDeviation` by `k`.

3. **Tight containment masking & outside-ink protection (never erase undamaged contours).**
   - Always pass the exact detected defect rectangles to `svg_patch.py --mask-rects "X1,Y1,W1,H1;..."` using its **tight default two-stage containment mask** (`--mask-pad 3 --mask-inner-blur 3.0 --mask-outer-blur 1.2 --mask-radius 5 --protect-outside-ink 125`), which automatically preserves undamaged dark ink lines outside the defect rects from feather erasure. Do NOT inflate `--mask-pad` to `12+` px.
   - **Supersample SVG 2×–8×** via `svg_patch.py`:
     - `8×` for tiny/curved details under `220 px`
     - `4×` for medium patches `200–500 px`
     - `2×` only when matching crisp pixel-art edges
   - Use Mitchell downsampling + subtle RGBA blur (`--filter Mitchell --blur 0.28..0.32`) for painted/cel-shaded art; `--blur 0` only for crisp pixel-art.
   - Do NOT blindly run `seam_blend.py` across ink contours — prefer tight `--mask-rects` or SVG internal `<mask>` so no seam exists. If a hard rectangular seam still appears, run `seam_blend.py` with `--protect-ink 65` and/or `--skip side:lo-hi`.

4. **Verify visually AND numerically (contour continuity + outside-ink protection + `band_match`).**
   - Generate and inspect:
     ```bash
     python3 tools/drawing/img_inspect.py compare input.png output.png /tmp/cmp.png --box PX-20,PY-20,PW+40,PH+40 --scale 2
     python3 tools/drawing/img_inspect.py diff input.png output.png /tmp/diff.png --gain 6 --allow-box AX,AY,AW,AH
     python3 tools/drawing/img_inspect.py stats output.png --before input.png --box DX,DY,DW,DH
     ```
   - Open `/tmp/cmp.png` and `/tmp/diff.png` with `Read`.
   - **Check 4 strict invariants before stopping:**
     1. **Zero contour erasure or broken entries:** `stats --before` reports `contour_entry: OK` and `contour_outside: OK`, and `/tmp/cmp.png` shows incoming/outgoing ink lines flowing smoothly at matching width, tangent, and darkness (no kinks, shifted steps, double-lines, or erased outer silhouettes).
     2. **Tight containment:** `/tmp/diff.png` shows changes tightly confined to the defect rectangles + narrow feather halo, with undamaged neighbors and gaps untouched.
     3. **Organic shading & color accuracy (`band_match`):** feathered seams hide large interior color errors in 1-pixel `1px_step`. Check `stats`'s **`band_match`** on EVERY defect rect: **never stop while any non-`[ink_split]` border segment flags `[TOO PALE]`, `[TOO DARK]`, `[COLOR DRIFT]`, or `d > 10.0`!** Fix mismatches by adjusting that region's actual `linearGradient` / curved shadow `<path>` (NEVER by slapping a `<rect>` strip on top!).
     4. **Matching finish & highlights:** specular ribbons, shadows, and secondary silhouettes match the surrounding artwork's fluidity and delicacy, with zero rectangular edge ghosting or invented cartoon droplets.

5. **Output hygiene.**
   - Always save final PNGs as 8-bit RGB (`PNG24:`), enforced automatically by `svg_patch.py` and `cutout_compose.py banner`.
   - Never overwrite the original source file unless explicitly requested.
   - Keep intermediate SVGs/crops/masks in `/tmp` or the isolated working directory.

## 3. Text-Only Fallback
If `Read` on an image returns `Error: this server has no --mmproj`, rely on:
- `img_inspect.py detect`, `img_inspect.py trace` (which prints exact smooth Bézier SVG paths, border tangents, and spatial 4-border hexes in text!),
- `img_inspect.py ascii` on the padded crop and `/tmp/ghost.png`,
- `img_inspect.py stats` (checking BOTH `1px_step` and `band_match` on every defect rect).
