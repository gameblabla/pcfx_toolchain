#!/usr/bin/env python3
"""Chroma-key + morphological ink cutout extractor and layered banner compositor.

Generalized from /tmp/refine.sh, /tmp/nscover.sh, and /tmp/compose.sh.

Examples:
  cutout_compose.py key in.png cutout.png --colors '#776655,#aa9988,#ddccbb' --dilate 1
  cutout_compose.py glow title.png title_glow.png --dilate 4 --blur 3 --color '#030c26'
  cutout_compose.py banner bg.png out.png --size 630x500 --layers fg.png:-82,0,896 title.png:17,31,336
"""
import argparse
import os
import subprocess
import tempfile


def run(cmd):
    subprocess.run(cmd, check=True)


def cmd_key(args):
    cmd = ["magick", args.input]
    for col in args.colors.split(","):
        col = col.strip()
        if col:
            cmd += ["-fuzz", f"{args.fuzz}%", "-transparent", col]
    with tempfile.TemporaryDirectory(prefix="cutout_") as tmp:
        key_mask = os.path.join(tmp, "key.png")
        cmd += ["-alpha", "extract", key_mask]
        run(cmd)

        final_mask = key_mask
        if args.dilate > 0:
            ink = os.path.join(tmp, "ink.png")
            run([
                "magick", args.input, "-transparent", "black", "-alpha", "extract",
                key_mask, "-compose", "darken", "-composite",
                "-morphology", "Dilate", f"Diamond:{args.dilate}",
                ink,
            ])
            final_mask = os.path.join(tmp, "mask.png")
            run(["magick", key_mask, ink, "-compose", "darken", "-composite", final_mask])

        # Optional local morphological close to patch holes in dark hair/armor (mirrors refine.sh)
        if args.close_box:
            closed = os.path.join(tmp, "closed.png")
            ccmd = ["magick", final_mask]
            for region in args.close_box:
                ccmd += ["-region", region, "-morphology", "Close", "Diamond", "+region"]
            ccmd.append(closed)
            run(ccmd)
            final_mask = closed

        # Optional floodfill cleanup from exterior gap seed(s) (mirrors refine.sh)
        if args.floodfill:
            for idx, seed_pt in enumerate(args.floodfill):
                sx, sy = seed_pt.split(",", 1)
                ff = os.path.join(tmp, f"ff_{idx}.png")
                run([
                    "magick", args.input,
                    "-fill", "black", "-draw", f"color {sx.strip()},{sy.strip()} floodfill",
                    "-transparent", "black", "-alpha", "extract",
                    "-morphology", "Dilate", "Diamond",
                    final_mask, "-compose", "darken", "-composite",
                    ff,
                ])
                final_mask = ff

        run(["magick", args.input, final_mask, "-alpha", "off", "-compose", "CopyOpacity", "-composite", args.output])
    print(f"Extracted cutout -> {args.output}")


def cmd_poly(args):
    """Extract a cutout using an explicit SVG path mask (mirrors nscover.sh)."""
    size = subprocess.check_output(["identify", "-format", "%wx%h", args.input], text=True).strip()
    run([
        "magick", args.input,
        "(", "-size", size, "xc:black", "-fill", "white", "-draw", f"path '{args.path}'", ")",
        "-alpha", "off", "-compose", "CopyOpacity", "-composite",
        args.output,
    ])
    print(f"Extracted polygon cutout ({size}) -> {args.output}")


def cmd_glow(args):
    run([
        "magick", args.input,
        "(", "+clone", "-channel", "A", "-morphology", "Dilate", f"Disk:{args.dilate}", "+channel",
        "-fill", args.color, "-colorize", "100", "-blur", f"0x{args.blur}", ")",
        "+swap", "-compose", "over", "-composite",
        args.output,
    ])
    print(f"Added outer glow ({args.color}) -> {args.output}")


def cmd_banner(args):
    tw, th = map(int, args.size.lower().split("x"))
    cmd = [
        "magick", args.background,
        "-resize", f"{tw}x{th}^", "-gravity", "center", "-extent", f"{tw}x{th}",
    ]
    if args.bg_blur > 0:
        cmd += ["-blur", f"0x{args.bg_blur}"]
    if args.top_gradient:
        c1, c2 = args.top_gradient.split(",")
        cmd += [
            "(", "-size", f"{tw}x{int(th * 0.65)}", f"gradient:{c1}-{c2}", ")",
            "-gravity", "northwest", "-compose", "over", "-composite",
        ]
    for spec in args.layers:
        # format: path:x,y[:width]
        path, rest = spec.split(":", 1)
        parts = rest.split(",")
        x, y = int(parts[0]), int(parts[1])
        w = int(parts[2]) if len(parts) > 2 else None
        if w:
            cmd += ["(", path, "-resize", f"{w}x", ")"]
        else:
            cmd += [path]
        cmd += ["-gravity", "northwest", "-geometry", f"{x:+d}{y:+d}", "-compose", "over", "-composite"]

    cmd += ["-depth", "8", f"PNG24:{args.output}"]
    run(cmd)
    print(f"Composed banner {tw}x{th} -> {args.output}")


def main():
    p = argparse.ArgumentParser(description="Cutout extraction & layered banner compositor")
    sub = p.add_subparsers(dest="cmd", required=True)

    pk = sub.add_parser("key")
    pk.add_argument("input")
    pk.add_argument("output")
    pk.add_argument("--colors", required=True, help="Comma-separated hex background colors")
    pk.add_argument("--fuzz", type=float, default=0.0)
    pk.add_argument("--dilate", type=int, default=1,
                    help="Remove outer black bg pixels touching keyed colors while keeping interior black ink (default: 1)")
    pk.add_argument("--close-box", action="append", default=[],
                    help="Local WxH+X+Y region to morphology-Close hair/armor holes (repeatable)")
    pk.add_argument("--floodfill", action="append", default=[],
                    help="Seed X,Y for black floodfill gap cleanup (repeatable)")
    pk.set_defaults(func=cmd_key)

    pp = sub.add_parser("poly")
    pp.add_argument("input")
    pp.add_argument("output")
    pp.add_argument("--path", required=True, help="ImageMagick SVG path string (e.g. 'M0,400 L...')")
    pp.set_defaults(func=cmd_poly)

    pg = sub.add_parser("glow")
    pg.add_argument("input")
    pg.add_argument("output")
    pg.add_argument("--dilate", type=int, default=4)
    pg.add_argument("--blur", type=float, default=3.0)
    pg.add_argument("--color", default="#030c26")
    pg.set_defaults(func=cmd_glow)

    pb = sub.add_parser("banner")
    pb.add_argument("background")
    pb.add_argument("output")
    pb.add_argument("--size", default="630x500")
    pb.add_argument("--bg-blur", type=float, default=0.72)
    pb.add_argument("--top-gradient", default="#060721,#16143c00", help="Start,End colors or empty")
    pb.add_argument("--layers", nargs="*", default=[], help="path:x,y[,width]")
    pb.set_defaults(func=cmd_banner)

    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
