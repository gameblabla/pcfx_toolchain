#!/usr/bin/env python3
"""Render a visual contact sheet sweeping candidate widths & plane orders for raw PC-98 buffers.

Helps identify an unknown 4bpp planar layout (e.g. BRGE vs RGBE vs row-interleaved)
in a single command instead of writing trial-and-error scripts.
"""

import argparse
import os
import sys

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = None

DEFAULT_PAL = []
for _i in range(16):
    # High-contrast PC-98-like default 16-color palette
    _r = (255 if (_i & 2) else 0) if (_i & 8) else (170 if (_i & 2) else 0)
    _g = (255 if (_i & 4) else 0) if (_i & 8) else (170 if (_i & 4) else 0)
    _b = (255 if (_i & 1) else 0) if (_i & 8) else (170 if (_i & 1) else 0)
    DEFAULT_PAL.extend((_r, _g, _b))
DEFAULT_PAL.extend([0] * (768 - len(DEFAULT_PAL)))


def decode_planar_block(data: bytes, w: int, h: int, order: str, interleaved: bool):
    rb = (w + 7) // 8
    bit_map = {"B": 0, "R": 1, "G": 2, "E": 3}
    bits = [bit_map[c] for c in order]
    px = bytearray(w * h)
    plane_sz = rb * h
    for y in range(h):
        for bx in range(rb):
            if interleaved:
                base = (y * rb + bx) * 4
                if base + 4 > len(data):
                    continue
                p0, p1, p2, p3 = data[base], data[base + 1], data[base + 2], data[base + 3]
            else:
                if 3 * plane_sz + y * rb + bx >= len(data):
                    continue
                p0 = data[0 * plane_sz + y * rb + bx]
                p1 = data[1 * plane_sz + y * rb + bx]
                p2 = data[2 * plane_sz + y * rb + bx]
                p3 = data[3 * plane_sz + y * rb + bx]
            for bit in range(8):
                x = bx * 8 + bit
                if x >= w:
                    break
                s = 7 - bit
                px[y * w + x] = (
                    (((p0 >> s) & 1) << bits[0])
                    | (((p1 >> s) & 1) << bits[1])
                    | (((p2 >> s) & 1) << bits[2])
                    | (((p3 >> s) & 1) << bits[3])
                )
    im = Image.new("P", (w, h))
    im.putpalette(DEFAULT_PAL)
    im.putdata(px)
    return im.convert("RGB")


def main():
    if Image is None:
        print("ERROR: Pillow is required for pc98_gfx_sweep.py", file=sys.stderr)
        return 1
    ap = argparse.ArgumentParser(description="Contact-sheet sweeper for raw PC-98 4bpp buffers")
    ap.add_argument("raw", help="Raw binary file")
    ap.add_argument("out", help="Output PNG contact sheet")
    ap.add_argument("--offset", type=lambda s: int(s, 0), default=0, help="Start byte offset (default 0)")
    ap.add_argument("--widths", default="64,128,256,320,640", help="Comma-separated candidate widths")
    ap.add_argument("--height", type=int, default=64, help="Rows to preview per cell (default 64)")
    ap.add_argument("--orders", default="BRGE,RGBE", help="Comma-separated plane orders")
    args = ap.parse_args()

    raw = open(args.raw, "rb").read()[args.offset :]
    widths = [int(x) for x in args.widths.split(",") if x.strip()]
    orders = [x.strip().upper() for x in args.orders.split(",") if x.strip()]
    modes = [(o, False) for o in orders] + [(o, True) for o in orders]

    cell_w, cell_h = 240, 96
    pad = 8
    label_h = 16
    sheet_w = pad + len(widths) * (cell_w + pad)
    sheet_h = pad + len(modes) * (cell_h + label_h + pad)
    sheet = Image.new("RGB", (sheet_w, sheet_h), (24, 24, 28))
    draw = ImageDraw.Draw(sheet)

    for r_idx, (order, ilv) in enumerate(modes):
        for c_idx, w in enumerate(widths):
            h = args.height
            rb = (w + 7) // 8
            max_h = max(1, len(raw) // max(1, rb * 4))
            eff_h = min(h, max_h)
            im = decode_planar_block(raw, w, eff_h, order, ilv)
            im = im.resize((cell_w, cell_h), Image.NEAREST)
            x0 = pad + c_idx * (cell_w + pad)
            y0 = pad + r_idx * (cell_h + label_h + pad)
            draw.text((x0, y0), f"w={w} h={eff_h} {order} {'ilv' if ilv else 'pln'}", fill=(230, 230, 230))
            sheet.paste(im, (x0, y0 + label_h))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    sheet.save(args.out)
    print(f"Wrote sweep contact sheet ({sheet_w}x{sheet_h}): {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
