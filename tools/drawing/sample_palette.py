#!/usr/bin/env python3
"""Sample dominant hex colors and brightness ramps from an image region.

Helps match SVG cel-shading fills, shadows, highlights, and ink colors
to the exact palette of the source frame.

Example:
  sample_palette.py c34.png --box 0,600,200,180 --colors 12
"""
import argparse
import numpy as np
from PIL import Image


def parse_box(s: str):
    parts = [int(p.strip()) for p in s.split(",")]
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("box must be X,Y,W,H")
    return parts


def main():
    p = argparse.ArgumentParser(description="Sample exact/quantized hex palette from image region")
    p.add_argument("input")
    p.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    p.add_argument("--colors", type=int, default=16, help="Max quantized colors (default: 16)")
    args = p.parse_args()

    im = Image.open(args.input).convert("RGB")
    if args.box:
        x, y, w, h = args.box
        im = im.crop((x, y, x + w, y + h))

    arr = np.asarray(im, dtype=np.uint8).reshape(-1, 3)
    unique, counts = np.unique(arr, axis=0, return_counts=True)
    order = np.argsort(-counts)

    if len(unique) <= args.colors:
        sel = unique[order]
        sel_counts = counts[order]
        mode = "exact"
    else:
        q = im.quantize(colors=args.colors, method=Image.Quantize.MEDIANCUT)
        pal = np.array(q.getpalette()[: args.colors * 3], dtype=np.uint8).reshape(-1, 3)
        idx, qcounts = np.unique(np.asarray(q), return_counts=True)
        qorder = np.argsort(-qcounts)
        sel = pal[idx[qorder]]
        sel_counts = qcounts[qorder]
        mode = "quantized"

    total = arr.shape[0]
    print(f"# Palette ({mode}, {len(unique)} unique pixels, region {im.width}x{im.height})")
    for rgb, cnt in zip(sel, sel_counts):
        r, g, b = int(rgb[0]), int(rgb[1]), int(rgb[2])
        luma = 0.2126 * r + 0.7152 * g + 0.0722 * b
        print(f"#{r:02x}{g:02x}{b:02x}  rgb({r:3d},{g:3d},{b:3d})  luma={luma:5.1f}  {100.0 * cnt / total:5.2f}%")


if __name__ == "__main__":
    main()
