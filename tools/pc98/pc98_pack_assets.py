#!/usr/bin/env python3
"""Pack a PNG into a PC-FX 480i 8bpp KING + optional dual-VDC asset pack (.pak + .h).

Uses the verified PC-FX layouts:
  - KING BG0 8bpp 256x512 (240 lines field 0 + 16-line gap + 240 lines field 1),
    packed with even/left pixel in the HIGH byte of each 16-bit KRAM word (little-endian
    in memory as [odd, even] or written directly via pcfx_kram_write_block()).
  - Palette converted to HuC6261 Y8U4V4 with index 0 reserved as transparent and
    near-neutral greys snapped to U4=V4=8 to avoid green/purple tinting.
  - Sector-aligned output (2048-byte boundaries) ready for CD APPEND / pcfx_cd_pak.h.
"""

import argparse
import os
import struct
import sys

try:
    from PIL import Image
except ImportError:
    Image = None

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pc98_gfx_tool as gfx  # noqa: E402


def snap_y8u4v4(r: int, g: int, b: int, illegal=None) -> int:
    if max(r, g, b) - min(r, g, b) <= 20:
        return round(0.299 * r + 0.587 * g + 0.114 * b) << 8 | 0x88
    return gfx.rgb8_to_y8u4v4(r, g, b, illegal)[0]


def pack_king_8bpp_480i(im_rgb, illegal=None) -> tuple[bytes, list[int]]:
    """Quantize to 255 opaque colors (indices 1..255; 0 = transparent) and emit
    256x512 8bpp KRAM words (2 fields separated by 16-row gap).
    """
    im_resized = im_rgb.resize((256, 480), Image.LANCZOS)
    im_q = im_resized.quantize(colors=255, method=Image.MEDIANCUT)
    raw_pal = im_q.getpalette() or []
    n_used = min(255, len(raw_pal) // 3)
    pal_y8u4v4 = [0x0088]  # index 0 = transparent
    for i in range(n_used):
        r, g, b = raw_pal[i * 3 : i * 3 + 3]
        pal_y8u4v4.append(snap_y8u4v4(r, g, b, illegal))

    px = list(im_q.get_flattened_data() if hasattr(im_q, "get_flattened_data") else im_q.getdata())
    # Shift palette indices by +1 so index 0 is never used for opaque pixels.
    words = bytearray()

    def write_row(src_row_y: int):
        base = src_row_y * 256
        for x in range(0, 256, 2):
            left = px[base + x] + 1
            right = px[base + x + 1] + 1
            w = (left << 8) | right  # KRAM 8bpp: left pixel = HIGH byte
            words.extend(struct.pack("<H", w))

    # Field 0 (even lines: 0, 2, 4, ... 478)
    for fy in range(240):
        write_row(fy * 2)
    # 16-row gap
    words.extend(bytes(16 * 128 * 2))
    # Field 1 (odd lines: 1, 3, 5, ... 479)
    for fy in range(240):
        write_row(fy * 2 + 1)

    return bytes(words), pal_y8u4v4


def pad_sector(buf: bytes) -> bytes:
    rem = len(buf) % 2048
    return buf if rem == 0 else buf + bytes(2048 - rem)


def main():
    if Image is None:
        print("ERROR: Pillow is required for pc98_pack_assets.py", file=sys.stderr)
        return 1
    ap = argparse.ArgumentParser(description="Pack PNG into 480i KING 8bpp sector-aligned .pak + .h")
    ap.add_argument("image", help="Input PNG image")
    ap.add_argument("out_dir", help="Output directory (writes assets.pak and assets_meta.h)")
    ap.add_argument("--prefix", default="ASSET", help="C macro prefix (default ASSET)")
    ap.add_argument("--illegal", action="store_true",
                    help="allow colours outside 0..255, for LCDs and upscalers only: CRTs smear them")
    args = ap.parse_args()
    illegal = gfx.yuv.illegal_allowed(args.illegal or None)

    im = Image.open(args.image).convert("RGB")
    king_raw, pal = pack_king_8bpp_480i(im, illegal)
    king_padded = pad_sector(king_raw)
    king_sectors = len(king_padded) // 2048

    os.makedirs(args.out_dir, exist_ok=True)
    pak_path = os.path.join(args.out_dir, "assets.pak")
    hdr_path = os.path.join(args.out_dir, "assets_meta.h")

    with open(pak_path, "wb") as f:
        f.write(king_padded)

    p = args.prefix.upper()
    lines = [
        "#ifndef PC98_ASSETS_META_H",
        "#define PC98_ASSETS_META_H",
        "#include <pcfx/types.h>",
        f"#define {p}_KING_OFFSET_SECTORS 0u",
        f"#define {p}_KING_SECTORS        {king_sectors}u",
        f"#define {p}_KING_BYTES          {len(king_raw)}u",
        f"#define {p}_KING_WORDS          {len(king_raw) // 2}u",
        f"#define {p}_PAL_COUNT           {len(pal)}u",
        f"static const u16 {p.lower()}_palette[{len(pal)}] = {{",
    ]
    for i in range(0, len(pal), 8):
        chunk = ", ".join(f"0x{v:04X}u" for v in pal[i : i + 8])
        lines.append(f"    {chunk},")
    lines.extend(["};", "#endif /* PC98_ASSETS_META_H */", ""])
    with open(hdr_path, "w") as f:
        f.write("\n".join(lines))

    print(f"Packed {args.image} -> {pak_path} ({len(king_padded):,} B, {king_sectors} sectors) + {hdr_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
