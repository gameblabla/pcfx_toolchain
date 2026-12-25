#!/usr/bin/env python3
"""Quadratic boundary seam blender for patched rectangular regions.

Generalized from /tmp/blend38.cjs. Pulls edge pixels smoothly toward adjacent
unmodified border pixels outside the patch rectangle using quadratic falloff,
while optionally protecting dark ink contours that cross a border.

Example:
  seam_blend.py patched.png out.png --box 635,1239,72,76 \
      --left 10 --right 14 --top 3 --bottom 17 --protect-ink 70
  seam_blend.py patched.png out.png --box 635,1239,72,76 \
      --skip bottom:21-39;left:8-12;right:6-15
"""
import argparse
import numpy as np
from PIL import Image


def parse_box(s: str):
    parts = [int(p.strip()) for p in s.split(",")]
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("box must be X,Y,W,H")
    return parts


def parse_skips(s: str):
    """Parse 'bottom:21-39;left:8-12;right:6-15' into dict[side] -> list[(lo, hi)]."""
    out = {"top": [], "bottom": [], "left": [], "right": []}
    if not s:
        return out
    for item in s.split(";"):
        item = item.strip()
        if not item:
            continue
        side, rng = item.split(":", 1)
        side = side.strip().lower()
        if side not in out:
            raise argparse.ArgumentTypeError(f"unknown side {side!r} in --skip")
        lo, hi = [int(v.strip()) for v in rng.split("-", 1)]
        out[side].append((lo, hi))
    return out


def in_skip(ranges, coord):
    return any(lo <= coord <= hi for lo, hi in ranges)


def main():
    p = argparse.ArgumentParser(description="Blend patch borders into surrounding pixels")
    p.add_argument("input")
    p.add_argument("output")
    p.add_argument("--box", type=parse_box, required=True, help="Patch region X,Y,W,H")
    p.add_argument("--left", type=int, default=8, help="Blend width from left border")
    p.add_argument("--right", type=int, default=8, help="Blend width from right border")
    p.add_argument("--top", type=int, default=6, help="Blend height from top border")
    p.add_argument("--bottom", type=int, default=8, help="Blend height from bottom border")
    p.add_argument("--protect-ink", type=float, default=65.0,
                   help="Skip blending where reference or edge pixel luma <= threshold (0 disables, default: 65)")
    p.add_argument("--ink-margin", type=int, default=1,
                   help="Extra pixels around detected ink crossings to skip (default: 1)")
    p.add_argument("--skip", type=parse_skips, default=parse_skips(""),
                   help="Explicit local coordinate intervals to skip: side:lo-hi;... (mirrors blend38.cjs)")
    args = p.parse_args()

    im = Image.open(args.input).convert("RGB")
    arr = np.asarray(im, dtype=np.float32).copy()
    orig = arr.copy()
    luma = 0.2126 * orig[:, :, 0] + 0.7152 * orig[:, :, 1] + 0.0722 * orig[:, :, 2]
    H, W, _ = arr.shape
    x0, y0, pw, ph = args.box

    def is_ink_1d(side_luma, inside_luma, length):
        if args.protect_ink <= 0:
            return np.zeros(length, dtype=bool)
        bad = (side_luma <= args.protect_ink) | (inside_luma <= args.protect_ink)
        if args.ink_margin > 0 and bad.any():
            dil = bad.copy()
            for d in range(1, args.ink_margin + 1):
                dil[d:] |= bad[:-d]
                dil[:-d] |= bad[d:]
            bad = dil
        return bad

    ink_top = is_ink_1d(luma[y0 - 1, x0:x0 + pw], luma[y0, x0:x0 + pw], pw) if y0 > 0 else np.zeros(pw, bool)
    ink_bot = is_ink_1d(luma[y0 + ph, x0:x0 + pw], luma[y0 + ph - 1, x0:x0 + pw], pw) if y0 + ph < H else np.zeros(pw, bool)
    ink_left = is_ink_1d(luma[y0:y0 + ph, x0 - 1], luma[y0:y0 + ph, x0], ph) if x0 > 0 else np.zeros(ph, bool)
    ink_right = is_ink_1d(luma[y0:y0 + ph, x0 + pw], luma[y0:y0 + ph, x0 + pw - 1], ph) if x0 + pw < W else np.zeros(ph, bool)

    def blend_px(ax, ay, rx, ry, dist):
        if dist >= 1.0:
            return
        if not (0 <= rx < W and 0 <= ry < H and 0 <= ax < W and 0 <= ay < H):
            return
        t = (1.0 - dist) ** 2
        arr[ay, ax] += (arr[ry, rx] - arr[ay, ax]) * t

    for y in range(ph):
        ay = y0 + y
        for x in range(pw):
            ax = x0 + x
            if args.top > 0 and y < args.top and not ink_top[x] and not in_skip(args.skip["top"], x):
                blend_px(ax, ay, ax, y0 - 1, (y + 0.25) / args.top)
            if args.bottom > 0 and y >= ph - args.bottom and not ink_bot[x] and not in_skip(args.skip["bottom"], x):
                blend_px(ax, ay, ax, y0 + ph, (ph - 0.75 - y) / args.bottom)
            if args.left > 0 and x < args.left and not ink_left[y] and not in_skip(args.skip["left"], y):
                blend_px(ax, ay, x0 - 1, ay, (x + 0.25) / args.left)
            if args.right > 0 and x >= pw - args.right and not ink_right[y] and not in_skip(args.skip["right"], y):
                blend_px(ax, ay, x0 + pw, ay, (pw - 0.75 - x) / args.right)

    Image.fromarray(np.clip(np.round(arr), 0, 255).astype(np.uint8)).save(args.output)
    print(f"Seam-blended box {args.box} (L={args.left} R={args.right} T={args.top} B={args.bottom} protect_ink={args.protect_ink}) -> {args.output}")


if __name__ == "__main__":
    main()
