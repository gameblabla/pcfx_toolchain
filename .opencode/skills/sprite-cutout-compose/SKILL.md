---
name: sprite-cutout-compose
description: Extract clean character/object cutouts from flat or multi-color retro/PC-98 backgrounds using chroma-keying, outer-black background cleanup (preserving interior black ink), local morphology closing, floodfill gap removal, polygon path masking, outer halos/glows, and multi-layer banner composition.
---

# Sprite Cutout Extraction & Layered Banner Composition

Use this skill for cutting sprites/portraits out of flat or 16-color indexed backgrounds (e.g., PC-98 stills) and compositing promotional banners, covers, or layered scenes.

## Tool

`tools/drawing/cutout_compose.py` (`key`, `poly`, `glow`, `banner`) + `tools/drawing/img_inspect.py alpha`.

## Workflow

1. **Sample exact background hex colors to key out.**
   ```bash
   python3 tools/drawing/sample_palette.py source.png --colors 16
   ```

2. **Extract cutout (`key` for chroma-keyed backgrounds, `poly` for hard silhouette paths).**
   - **Chroma-key + outer-black cleanup:**
     ```bash
     python3 tools/drawing/cutout_compose.py key source.png /tmp/cutout.png \
       --colors '#776655,#aa9988,#ddccbb' --fuzz 0 --dilate 1 \
       --close-box 130x140+350+5 --floodfill 280,290
     ```
     - **Important exact behavior of `--dilate 1`:** it intersects `(non-black) ∩ (non-keyed-bg)` and diamond-dilates the opaque mask, then darkens with the key mask. That **removes outer pure-black background/dither pixels touching keyed colors** while **keeping interior black ink lines** surrounded by foreground pixels intact!
     - `--close-box WxH+X+Y` (repeatable) runs local morphological `Close Diamond` to patch tiny holes inside dark hair or armor without altering the outer silhouette.
     - `--floodfill X,Y` (repeatable) seeds a black floodfill from an exterior gap coordinate to remove enclosed background pockets without eating the subject.
   - **Polygon / SVG path cutout (for complex backgrounds):**
     ```bash
     python3 tools/drawing/cutout_compose.py poly source.png /tmp/mech.png \
       --path "M0,400 L0,324 120,324 ... Z"
     ```

3. **Inspect alpha matte on a contrasting background (cyan/magenta).**
   ```bash
   python3 tools/drawing/img_inspect.py alpha /tmp/cutout.png /tmp/alpha_check.png \
     --bg cyan --scale 3
   ```
   Open `/tmp/alpha_check.png` with `Read` (when vision/`--mmproj` is enabled) to spot stray speckles, holes inside dark hair/armor, or fringe pixels. Adjust `--close-box`, `--floodfill`, `--fuzz` (1–5%), or refine manually with ImageMagick `-fill white/black -draw 'polygon ...'`.

4. **Add outer halo/glow to title logos or foreground silhouettes.**
   ```bash
   python3 tools/drawing/cutout_compose.py glow /tmp/title.png /tmp/title_glow.png \
     --dilate 4 --blur 3 --color '#030c26'
   ```

5. **Compose final layered banner.**
   ```bash
   python3 tools/drawing/cutout_compose.py banner bg.png output.png \
     --size 630x500 --bg-blur 0.72 --top-gradient '#060721,#16143c00' \
     --layers /tmp/midground.png:-42,190,480 /tmp/cutout.png:-82,0,896 /tmp/title_glow.png:17,31,336
   ```
   Layer spec format is `path:x,y` or `path:x,y,target_width`.


## Pitfalls
- Always check cutouts on a bright contrasting color (`cyan` or `magenta`), never black or white alone.
- For indexed PNGs with dithered backgrounds, `--fuzz 0` with the exact sampled hex list is cleaner than high `--fuzz`, which can eat foreground pixels.
- If a subject has a 1-px black outer outline touching a keyed color that you want to **keep**, use `--dilate 0` (since `--dilate 1` removes black pixels touching keyed background colors).
