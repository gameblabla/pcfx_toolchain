#!/usr/bin/env python3
"""Generic PC-98 4bpp planar graphics, 4-bit palette expansion, and EPX/Scale2X helper.

No game-specific offsets, headers, or asset tables.

Subcommands:
  scale2x SRC DST        Upscale a PNG or directory of PNGs by 2x using EPX/Scale2X
  expand-pal4 PAL        Expand 4-bit PC-98 RGB palette (0..15) via c*17 -> HuC6261 Y8U4V4
  pal-table OUT.h        All 4096 PC-98 colours (0GRB) as a C table, for palettes that change at run time
  decode-planar RAW OUT  Decode a raw 4bpp planar bitmap (B,R,G,E order by default)
"""

import argparse
import os
import sys

try:
    from PIL import Image
except ImportError:
    Image = None


sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "PCFX_Skills", "pcfx-yuv-palette"))
import rgb_to_yuv as yuv  # noqa: E402  (the toolkit's one converter: legal colours unless PCFX_ILLEGAL_COLORS=1)


def rgb8_to_y8u4v4(r: int, g: int, b: int, illegal=None) -> tuple[int, int, int, int]:
    """Convert 8-bit RGB to HuC6261 16-bit Y8U4V4 word (Y in bits 15..8, U in 7..4, V in 3..0)."""
    word = yuv.rgb_to_yuv(r, g, b, illegal)
    return word, word >> 8, word >> 4 & 15, word & 15


def cmd_pal_table(args):
    """All 4096 PC-98 analog colours, for games that change their palette while they run."""
    illegal = yuv.illegal_allowed(args.illegal or None)
    words = [yuv.rgb_to_yuv((c >> 4 & 15) * 17, (c >> 8) * 17, (c & 15) * 17, illegal) for c in range(4096)]
    lines = ["/* pc98_gfx_tool.py pal-table: PC-98 colour 0GRB (4 bits each) -> HuC6261 Y8U4V4%s */"
             % (", ILLEGAL COLOURS ALLOWED: not for CRTs" if illegal else ""),
             "static const unsigned short %s[4096] = {" % args.name]
    lines += ["    " + " ".join("0x%04X," % w for w in words[i:i + 8]) for i in range(0, 4096, 8)]
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w") as f:
        f.write("\n".join(lines + ["};", ""]))
    print(f"4096 colours -> {args.out}")
    return 0


def epx_scale2x(img):
    """Apply Eric's Pixel Expansion / Scale2X to an RGB/RGBA/P Pillow image."""
    mode = img.mode
    if mode not in ("RGB", "RGBA", "P"):
        img = img.convert("RGBA")
        mode = "RGBA"
    w, h = img.size
    src = img.load()
    dst = Image.new(mode, (w * 2, h * 2))
    if mode == "P":
        pal = img.getpalette()
        if pal:
            dst.putpalette(pal)
    dp = dst.load()

    for y in range(h):
        ym = max(0, y - 1)
        yp = min(h - 1, y + 1)
        y2 = y * 2
        for x in range(w):
            xm = max(0, x - 1)
            xp = min(w - 1, x + 1)
            p = src[x, y]
            a = src[x, ym]
            b = src[xp, y]
            c = src[xm, y]
            d = src[x, yp]
            x2 = x * 2
            p1 = a if (c == a and c != d and a != b) else p
            p2 = b if (a == b and a != c and b != d) else p
            p3 = c if (d == c and d != b and c != a) else p
            p4 = d if (b == d and b != a and d != c) else p
            dp[x2, y2] = p1
            dp[x2 + 1, y2] = p2
            dp[x2, y2 + 1] = p3
            dp[x2 + 1, y2 + 1] = p4
    return dst


def cmd_scale2x(args):
    if Image is None:
        print("ERROR: Pillow is required for scale2x", file=sys.stderr)
        return 1
    if os.path.isdir(args.src):
        os.makedirs(args.dst, exist_ok=True)
        count = 0
        for root, _, files in os.walk(args.src):
            rel_dir = os.path.relpath(root, args.src)
            out_dir = os.path.join(args.dst, rel_dir) if rel_dir != "." else args.dst
            os.makedirs(out_dir, exist_ok=True)
            for fn in sorted(files):
                if not fn.lower().endswith(".png"):
                    continue
                im = Image.open(os.path.join(root, fn))
                epx_scale2x(im).save(os.path.join(out_dir, fn))
                count += 1
        print(f"Scale2X/EPX converted {count} PNGs -> {args.dst}")
        return 0
    im = Image.open(args.src)
    os.makedirs(os.path.dirname(os.path.abspath(args.dst)), exist_ok=True)
    out = epx_scale2x(im)
    out.save(args.dst)
    print(f"Scale2X/EPX {im.size[0]}x{im.size[1]} -> {out.size[0]}x{out.size[1]}: {args.dst}")
    return 0


def cmd_expand_pal4(args):
    raw = open(args.pal, "rb").read()
    if len(raw) % 3 != 0:
        print(f"ERROR: palette byte length {len(raw)} is not a multiple of 3", file=sys.stderr)
        return 1
    n = len(raw) // 3
    print(f"Palette entries: {n}")
    for i in range(n):
        r4, g4, b4 = raw[i * 3], raw[i * 3 + 1], raw[i * 3 + 2]
        if max(r4, g4, b4) > 15:
            print(f"  WARN idx {i}: value > 15 ({r4},{g4},{b4}) — already 8-bit?", file=sys.stderr)
        r8, g8, b8 = r4 * 17, g4 * 17, b4 * 17
        word, y, u4, v4 = rgb8_to_y8u4v4(r8, g8, b8, args.illegal or None)
        notes = []
        if i == 0:
            notes.append("TRANSPARENT on PC-FX (remap if opaque!)")
        spread = max(r8, g8, b8) - min(r8, g8, b8)
        if spread <= 24 and (u4 != 8 or v4 != 8):
            notes.append("near-neutral: consider snapping U4=V4=8")
        note_s = f"  [{'; '.join(notes)}]" if notes else ""
        print(f"  {i:2d}: rgb4=({r4:2d},{g4:2d},{b4:2d}) rgb8=({r8:3d},{g8:3d},{b8:3d}) "
              f"-> 0x{word:04X} (Y={y:3d} U={u4:2d} V={v4:2d}){note_s}")
    return 0


def cmd_decode_planar(args):
    if Image is None:
        print("ERROR: Pillow is required for decode-planar", file=sys.stderr)
        return 1
    data = open(args.raw, "rb").read()
    w, h = args.width, args.height
    row_bytes = (w + 7) // 8
    plane_size = row_bytes * h
    need = plane_size * 4
    if len(data) < need:
        print(f"ERROR: need {need} bytes for {w}x{h} 4bpp planar, got {len(data)}", file=sys.stderr)
        return 1

    # Plane mapping string e.g. "BRGE" means file order B,R,G,E -> bits 0,1,2,3.
    order = args.planes.upper()
    bit_map = {"B": 0, "R": 1, "G": 2, "E": 3}
    bits = [bit_map[ch] for ch in order]

    img = Image.new("P", (w, h))
    if args.pal:
        raw_pal = open(args.pal, "rb").read()
        pal = []
        for i in range(16):
            if i * 3 + 2 < len(raw_pal):
                r, g, b = raw_pal[i * 3 : i * 3 + 3]
                if max(r, g, b) <= 15:
                    r, g, b = r * 17, g * 17, b * 17
                pal.extend((r, g, b))
            else:
                pal.extend((i * 17, i * 17, i * 17))
        pal.extend([0] * (768 - len(pal)))
    else:
        pal = []
        for i in range(16):
            v = i * 17
            pal.extend((v, v, v))
        pal.extend([0] * (768 - len(pal)))
    img.putpalette(pal)

    px = bytearray(w * h)
    for y in range(h):
        for bx in range(row_bytes):
            p0 = data[0 * plane_size + y * row_bytes + bx]
            p1 = data[1 * plane_size + y * row_bytes + bx]
            p2 = data[2 * plane_size + y * row_bytes + bx]
            p3 = data[3 * plane_size + y * row_bytes + bx]
            for bit in range(8):
                x = bx * 8 + bit
                if x >= w:
                    break
                s = 7 - bit
                idx = (
                    (((p0 >> s) & 1) << bits[0])
                    | (((p1 >> s) & 1) << bits[1])
                    | (((p2 >> s) & 1) << bits[2])
                    | (((p3 >> s) & 1) << bits[3])
                )
                px[y * w + x] = idx
    img.putdata(px)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    img.save(args.out)
    print(f"Decoded {w}x{h} 4bpp planar ({order}) -> {args.out}")
    return 0


def main():
    ap = argparse.ArgumentParser(description="Generic PC-98 4bpp planar, palette, and EPX/Scale2X tool")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_epx = sub.add_parser("scale2x", help="EPX/Scale2X upscale a PNG or directory")
    p_epx.add_argument("src")
    p_epx.add_argument("dst")

    p_pal = sub.add_parser("expand-pal4", help="Expand 4-bit RGB palette (0..15) to HuC6261 Y8U4V4")
    p_pal.add_argument("pal", help="Raw RGB triplet file (e.g. 48 bytes for 16 colors)")

    p_tab = sub.add_parser("pal-table", help="All 4096 PC-98 colours (0GRB) -> C table of Y8U4V4 words")
    p_tab.add_argument("out")
    p_tab.add_argument("--name", default="PC98_YUV", help="name of the C array (default PC98_YUV)")
    for q in (p_pal, p_tab):
        q.add_argument("--illegal", action="store_true",
                       help="allow colours outside 0..255, for LCDs and upscalers only: CRTs smear them")

    p_dec = sub.add_parser("decode-planar", help="Decode raw 4bpp planar bitmap to indexed PNG")
    p_dec.add_argument("raw")
    p_dec.add_argument("out")
    p_dec.add_argument("--width", type=int, required=True)
    p_dec.add_argument("--height", type=int, required=True)
    p_dec.add_argument("--planes", default="BRGE", help="Plane order in file (default BRGE)")
    p_dec.add_argument("--pal", help="Optional raw 48-byte RGB palette (4-bit or 8-bit)")

    args = ap.parse_args()
    if args.cmd == "scale2x":
        return cmd_scale2x(args)
    if args.cmd == "expand-pal4":
        return cmd_expand_pal4(args)
    if args.cmd == "pal-table":
        return cmd_pal_table(args)
    if args.cmd == "decode-planar":
        return cmd_decode_planar(args)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
