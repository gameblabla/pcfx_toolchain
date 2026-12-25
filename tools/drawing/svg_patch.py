#!/usr/bin/env python3
"""Render a supersampled SVG patch via Inkscape and composite onto a raster image.

Captures the core pipeline used across NightSlave restoration scripts:
  1. Inkscape rasterizes SVG at supersample * target_w.
  2. ImageMagick downsamples with Mitchell filter + optional subtle RGBA blur
     so crisp vector edges match scanned/painted cel-art.
  3. Optional feathered mask (two-stage multi-rect mask mirroring render26.sh,
     single auto-inset rounded rect, or custom grayscale mask PNG). Multiplies
     the mask with any existing SVG alpha channel instead of clobbering it.
  4. Saves depth-8 PNG24 output.

Example:
  svg_patch.py patch.svg base.png out.png --pos 150,1120 --size 450,250 \
      --supersample 4 --blur 0.32 --mask-rects 290,1178,247,123;205,1250,40,43
"""
import argparse
import os
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import numpy as np
from PIL import Image


def run(cmd):
    subprocess.run(cmd, check=True)


def parse_pair(s: str):
    parts = [int(p.strip()) for p in s.split(",")]
    if len(parts) != 2:
        raise argparse.ArgumentTypeError("expected A,B")
    return parts[0], parts[1]


def parse_rects(s: str):
    rects = []
    for item in s.split(";"):
        item = item.strip()
        if not item:
            continue
        parts = [int(p.strip()) for p in item.split(",")]
        if len(parts) != 4:
            raise argparse.ArgumentTypeError("each rect in --mask-rects must be X,Y,W,H")
        rects.append(tuple(parts))
    if not rects:
        raise argparse.ArgumentTypeError("--mask-rects requires at least one X,Y,W,H rect")
    return rects


def svg_aspect_ratio(svg_path: str):
    """Best-effort intrinsic W/H ratio from SVG viewBox or width/height."""
    try:
        root = ET.parse(svg_path).getroot()
        vb = root.attrib.get("viewBox")
        if vb:
            nums = [float(x) for x in re.split(r"[\s,]+", vb.strip()) if x]
            if len(nums) == 4 and nums[2] > 0 and nums[3] > 0:
                return nums[2] / nums[3]
        w_s = root.attrib.get("width", "")
        h_s = root.attrib.get("height", "")
        wm = re.match(r"([0-9.]+)", w_s)
        hm = re.match(r"([0-9.]+)", h_s)
        if wm and hm:
            w, h = float(wm.group(1)), float(hm.group(1))
            if w > 0 and h > 0:
                return w / h
    except Exception:
        pass
    return None


def layer_has_alpha(png_path: str) -> bool:
    """Return True if PNG has any pixel with alpha < 255."""
    out = subprocess.check_output(
        ["magick", png_path, "-alpha", "extract", "-format", "%[fx:minima]", "info:"],
        text=True,
    ).strip()
    try:
        return float(out) < 0.999
    except ValueError:
        return False


def build_two_stage_mask(rects, patch_pos, tw, th, supersample, pad, inner_blur, outer_blur, radius, out_path):
    """Build a Codex render26.sh-style two-stage feathered containment mask."""
    px, py = patch_pos
    sc = max(1, supersample)
    mw, mh = tw * sc, th * sc
    inner_cmds = []
    core_cmds = []
    outer_cmds = []
    for (rx, ry, rw, rh) in rects:
        # Convert image coordinates to local supersampled patch coordinates
        lx0 = (rx - px) * sc
        ly0 = (ry - py) * sc
        lx1 = (rx - px + rw) * sc
        ly1 = (ry - py + rh) * sc
        # Stage 1: rounded rect padded outward and blurred heavily
        ip = pad * sc
        ir = radius * sc
        inner_cmds.append(
            f"roundrectangle {lx0 - ip:.1f},{ly0 - ip:.1f} {lx1 + ip:.1f},{ly1 + ip:.1f} {ir:.1f},{ir:.1f}"
        )
        # Solid core reinforcement covering exact defect rect + tiny 1px AA margin
        cp = max(0, int(round(min(1.0, pad * 0.35) * sc)))
        core_cmds.append(
            f"rectangle {lx0 - cp:.1f},{ly0 - cp:.1f} {lx1 + cp:.1f},{ly1 + cp:.1f}"
        )
        # Stage 2: tight containment rect blurred softly so alpha never leaks far onto neighbors
        op = (pad + max(1, int(round(outer_blur * 0.8)))) * sc
        outer_cmds.append(
            f"rectangle {lx0 - op:.1f},{ly0 - op:.1f} {lx1 + op:.1f},{ly1 + op:.1f}"
        )

    with tempfile.TemporaryDirectory(prefix="mask2stage_") as mtmp:
        m_inner = os.path.join(mtmp, "inner.png")
        m_outer = os.path.join(mtmp, "outer.png")
        run([
            "magick", "-size", f"{mw}x{mh}", "xc:black",
            "-fill", "white",
            "-draw", " ".join(inner_cmds),
            "-blur", f"0x{inner_blur * sc:.2f}",
            "-level", "0,95%",
            "-fill", "white",
            "-draw", " ".join(core_cmds),
            "-blur", f"0x{max(0.5, 0.5 * sc):.2f}",
            "-resize", f"{tw}x{th}!",
            m_inner,
        ])
        run([
            "magick", "-size", f"{mw}x{mh}", "xc:black",
            "-fill", "white",
            "-draw", " ".join(outer_cmds),
            "-blur", f"0x{outer_blur * sc:.2f}",
            "-level", "0,85%",
            "-resize", f"{tw}x{th}!",
            m_inner,
            "-compose", "multiply", "-composite",
            out_path,
        ])


def protect_outside_ink_in_mask(mask_png, base_png, layer_png, rects, patch_pos, tw, th, ink_luma_thresh):
    """Attenuate feather mask alpha strictly OUTSIDE --mask-rects wherever the base image has
    undamaged dark ink that the patch layer would brighten/erase."""
    if ink_luma_thresh <= 0:
        return
    px, py = patch_pos
    base_im = Image.open(base_png).convert("RGB")
    bw, bh = base_im.size
    # Extract base patch region with edge clamping if patch extends slightly past canvas
    base_crop = Image.new("RGB", (tw, th), (255, 255, 255))
    sx0, sy0 = max(0, px), max(0, py)
    sx1, sy1 = min(bw, px + tw), min(bh, py + th)
    if sx1 > sx0 and sy1 > sy0:
        base_crop.paste(base_im.crop((sx0, sy0, sx1, sy1)), (sx0 - px, sy0 - py))
    base_arr = np.asarray(base_crop, dtype=np.float32)
    layer_arr = np.asarray(Image.open(layer_png).convert("RGB").resize((tw, th), Image.Resampling.BILINEAR), dtype=np.float32)
    mask_arr = np.asarray(Image.open(mask_png).convert("L").resize((tw, th), Image.Resampling.BILINEAR), dtype=np.float32)

    # Exact union of defect rects (inside these, patch always replaces freely; outside, protect undamaged ink)
    in_defect = np.zeros((th, tw), dtype=bool)
    for (rx, ry, rw, rh) in rects:
        x0 = max(0, rx - px)
        y0 = max(0, ry - py)
        x1 = min(tw, rx - px + rw)
        y1 = min(th, ry - py + rh)
        if x1 > x0 and y1 > y0:
            in_defect[y0:y1, x0:x1] = True

    base_luma = 0.2126 * base_arr[:, :, 0] + 0.7152 * base_arr[:, :, 1] + 0.0722 * base_arr[:, :, 2]
    layer_luma = 0.2126 * layer_arr[:, :, 0] + 0.7152 * layer_arr[:, :, 1] + 0.0722 * layer_arr[:, :, 2]

    # Outside defect rects: protect dark undamaged ink whenever patch is significantly brighter
    lo = max(10.0, ink_luma_thresh - 60.0)
    keep = np.clip((base_luma - lo) / max(1.0, ink_luma_thresh - lo), 0.0, 1.0)
    bright_t = np.clip((layer_luma - base_luma - 10.0) / 30.0, 0.0, 1.0)
    factor = np.where(in_defect, 1.0, 1.0 - bright_t * (1.0 - keep))
    out_mask = np.clip(np.round(mask_arr * factor), 0, 255).astype(np.uint8)
    Image.fromarray(out_mask, mode="L").save(mask_png)


def apply_mask_preserve_alpha(layer_png, mask_png, tw, th, out_png):
    """Multiply mask grayscale into layer alpha, preserving any internal SVG transparency."""
    if layer_has_alpha(layer_png):
        with tempfile.TemporaryDirectory(prefix="alpha_mul_") as atmp:
            la = os.path.join(atmp, "layer_a.png")
            ma = os.path.join(atmp, "mask_a.png")
            run(["magick", layer_png, "-alpha", "extract", la])
            run(["magick", mask_png, "-resize", f"{tw}x{th}!", "-alpha", "off", la, "-compose", "multiply", "-composite", ma])
            run(["magick", layer_png, ma, "-alpha", "off", "-compose", "CopyOpacity", "-composite", out_png])
    else:
        run([
            "magick", layer_png,
            "(", mask_png, "-resize", f"{tw}x{th}!", ")",
            "-alpha", "off", "-compose", "CopyOpacity", "-composite",
            out_png,
        ])


def main():
    p = argparse.ArgumentParser(description="Supersampled SVG patch renderer & compositor")
    p.add_argument("svg", help="Input SVG patch file")
    p.add_argument("base", help="Base raster image (PNG)")
    p.add_argument("output", help="Output PNG24 image")
    p.add_argument("--pos", type=parse_pair, default=(0, 0), help="Placement X,Y on base image")
    p.add_argument("--size", type=parse_pair, required=True, help="Target patch W,H in base image pixels")
    p.add_argument("--supersample", type=int, default=4, help="Inkscape export multiplier (default: 4)")
    p.add_argument("--filter", default="Mitchell", help="ImageMagick resize filter (default: Mitchell)")
    p.add_argument("--blur", type=float, default=0.32, help="Post-downsample RGBA blur sigma (default: 0.32, 0 disables)")
    p.add_argument("--feather", type=int, default=0, help="Auto-generate feathered edge mask with blur radius (px)")
    p.add_argument("--mask", default=None, help="Optional custom grayscale alpha mask PNG")
    p.add_argument("--mask-rects", type=parse_rects, default=None,
                   help="Two-stage feathered containment mask for defect rects in BASE coords: X,Y,W,H[;X2,Y2,W2,H2...]")
    p.add_argument("--mask-pad", type=int, default=3, help="Outward padding (px) around --mask-rects before feathering (default: 3)")
    p.add_argument("--mask-radius", type=int, default=5, help="Corner radius (px) for stage-1 rounded rect (default: 5)")
    p.add_argument("--mask-inner-blur", type=float, default=3.0, help="Stage-1 inner blur sigma in base px (default: 3.0)")
    p.add_argument("--mask-outer-blur", type=float, default=1.2, help="Stage-2 containment blur sigma in base px (default: 1.2)")
    p.add_argument("--protect-outside-ink", type=float, default=125.0,
                   help="Protect undamaged dark ink (luma < N) outside --mask-rects from being erased by feather bleed (default: 125, 0 disables)")
    p.add_argument("--mask-out", default=None, help="Optionally save the generated mask PNG")
    p.add_argument("--layer-out", default=None, help="Optionally save the downsampled patch layer PNG")
    args = p.parse_args()

    tw, th = args.size
    px, py = args.pos
    hi_w = tw * args.supersample

    svg_ar = svg_aspect_ratio(args.svg)
    tgt_ar = tw / float(th)
    if svg_ar is not None and abs(svg_ar - tgt_ar) / tgt_ar > 0.02:
        print(f"[warn] SVG aspect ratio ({svg_ar:.3f}) differs from --size {tw}x{th} ({tgt_ar:.3f}); "
              f"matching viewBox avoids distortion.", flush=True)

    with tempfile.TemporaryDirectory(prefix="svg_patch_") as tmp:
        hi_png = os.path.join(tmp, "hi.png")
        layer_png = args.layer_out or os.path.join(tmp, "layer.png")

        run(["inkscape", args.svg, f"--export-filename={hi_png}", f"--export-width={hi_w}"])

        cmd_resize = ["magick", hi_png, "-filter", args.filter, "-resize", f"{tw}x{th}!"]
        if args.blur > 0:
            cmd_resize += ["-channel", "RGBA", "-blur", f"0x{args.blur}", "+channel"]
        cmd_resize.append(layer_png)
        run(cmd_resize)

        patch_png = layer_png
        if args.mask:
            masked = os.path.join(tmp, "masked.png")
            apply_mask_preserve_alpha(layer_png, args.mask, tw, th, masked)
            patch_png = masked
        elif args.mask_rects:
            fmask = args.mask_out or os.path.join(tmp, "fmask2stage.png")
            build_two_stage_mask(
                args.mask_rects, (px, py), tw, th, args.supersample,
                args.mask_pad, args.mask_inner_blur, args.mask_outer_blur, args.mask_radius, fmask,
            )
            protect_outside_ink_in_mask(
                fmask, args.base, layer_png, args.mask_rects, (px, py), tw, th, args.protect_outside_ink,
            )
            masked = os.path.join(tmp, "masked.png")
            apply_mask_preserve_alpha(layer_png, fmask, tw, th, masked)
            patch_png = masked
        elif args.feather > 0:
            f = args.feather
            fmask = args.mask_out or os.path.join(tmp, "fmask.png")
            run([
                "magick", "-size", f"{tw}x{th}", "xc:black",
                "-fill", "white",
                "-draw", f"rectangle {f},{f} {tw - f - 1},{th - f - 1}",
                "-blur", f"0x{max(1.0, f * 0.6):.2f}",
                "-level", "0,95%",
                fmask,
            ])
            masked = os.path.join(tmp, "masked.png")
            apply_mask_preserve_alpha(layer_png, fmask, tw, th, masked)
            patch_png = masked

        geom = f"{px:+d}{py:+d}"
        run([
            "magick", args.base, patch_png,
            "-geometry", geom,
            "-compose", "over", "-composite",
            "-depth", "8", f"PNG24:{args.output}",
        ])
        print(f"Composited {args.svg} ({tw}x{th} @{args.supersample}x) at {geom} -> {args.output}")


if __name__ == "__main__":
    main()
