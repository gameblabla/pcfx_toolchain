#!/usr/bin/env python3
"""Synthetic end-to-end self-test for all Drawing_skills offline tools."""
import os
import subprocess
import sys
import tempfile
import numpy as np
from PIL import Image, ImageDraw

TOOLS = os.path.dirname(os.path.abspath(__file__))


def run(cmd):
    print("RUN:", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    with tempfile.TemporaryDirectory(prefix="drawing_skills_test_") as tmp:
        # 1. Build synthetic 320x200 cel-shaded test image with a blank white square defect
        base = os.path.join(tmp, "base.png")
        im = Image.new("RGB", (320, 200), (50, 72, 110))
        d = ImageDraw.Draw(im)
        d.rectangle([0, 120, 320, 200], fill=(70, 58, 92))
        d.ellipse([80, 40, 240, 170], fill=(224, 178, 152), outline=(28, 22, 34), width=3)
        d.rectangle([130, 80, 190, 140], fill=(255, 255, 255))  # synthetic defect
        im.save(base)

        # 2. sample_palette.py
        run([sys.executable, f"{TOOLS}/sample_palette.py", base, "--box", "80,40,160,130", "--colors", "6"])

        # 3. img_inspect.py (grid, crop, alpha, compare, diff, rotate)
        run([sys.executable, f"{TOOLS}/img_inspect.py", "grid", base, f"{tmp}/grid.png", "--box", "100,50,120,110", "--step", "20", "--scale", "3"])
        run([sys.executable, f"{TOOLS}/img_inspect.py", "crop", base, f"{tmp}/crop.png", "--box", "120,70,80,80", "--scale", "4"])
        run([sys.executable, f"{TOOLS}/img_inspect.py", "rotate", base, f"{tmp}/rot.png", "--box", "100,50,120,110", "--angle", "-30"])

        # 4. svg_patch.py (supersampled SVG overlay + Mitchell + blur + feathered mask)
        svg = os.path.join(tmp, "patch.svg")
        with open(svg, "w") as f:
            f.write("""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 80 80">
              <defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1">
                <stop offset="0%" stop-color="#e0b298"/><stop offset="100%" stop-color="#c99378"/>
              </linearGradient></defs>
              <rect x="0" y="0" width="80" height="80" fill="url(#g)"/>
              <path d="M10,55 Q40,25 70,55" fill="none" stroke="#1c1622" stroke-width="3" stroke-linecap="round"/>
            </svg>""")
        patched = os.path.join(tmp, "patched.png")
        run([sys.executable, f"{TOOLS}/svg_patch.py", svg, base, patched,
             "--pos", "120,70", "--size", "80,80", "--supersample", "4", "--blur", "0.32", "--feather", "8"])

        # 5. seam_blend.py
        blended = os.path.join(tmp, "blended.png")
        run([sys.executable, f"{TOOLS}/seam_blend.py", patched, blended,
             "--box", "120,70,80,80", "--left", "8", "--right", "8", "--top", "8", "--bottom", "8"])
        run([sys.executable, f"{TOOLS}/img_inspect.py", "compare", base, blended, f"{tmp}/cmp.png", "--box", "100,50,120,110", "--scale", "2"])
        run([sys.executable, f"{TOOLS}/img_inspect.py", "diff", base, blended, f"{tmp}/diff.png", "--gain", "5"])

        # 6. region_shift.mjs
        in_rgb, out_rgb = os.path.join(tmp, "in.rgb"), os.path.join(tmp, "out.rgb")
        run(["magick", blended, "-depth", "8", f"rgb:{in_rgb}"])
        run(["node", f"{TOOLS}/region_shift.mjs", in_rgb, out_rgb, "--w", "320", "--h", "200", "--box", "120,70,80,80", "--dx", "6", "--dy", "0", "--feather", "8"])
        run(["magick", "-size", "320x200", "-depth", "8", f"rgb:{out_rgb}", f"{tmp}/shifted.png"])

        # 7. atmosphere_paint (C++/OpenCV)
        run(["make", "-C", TOOLS])
        run([f"{TOOLS}/atmosphere_paint", blended, f"{tmp}/mist.png", "--mode", "both", "--box", "0,0,160,120", "--streams", "8", "--seed", "7"])

        # 8. cutout_compose.py
        run([sys.executable, f"{TOOLS}/cutout_compose.py", "key", base, f"{tmp}/cutout.png", "--colors", "#32486e,#463a5c", "--dilate", "1"])
        run([sys.executable, f"{TOOLS}/img_inspect.py", "alpha", f"{tmp}/cutout.png", f"{tmp}/alpha.png", "--bg", "cyan", "--scale", "2"])
        run([sys.executable, f"{TOOLS}/cutout_compose.py", "glow", f"{tmp}/cutout.png", f"{tmp}/glow.png", "--dilate", "3", "--blur", "2"])
        run([sys.executable, f"{TOOLS}/cutout_compose.py", "banner", base, f"{tmp}/banner.png", "--size", "320x250", "--layers", f"{tmp}/glow.png:20,10,200"])

        # 9. video_restore.py (synthetic 12-frame mp4)
        vid = os.path.join(tmp, "in.mp4")
        run(["ffmpeg", "-y", "-v", "error", "-loop", "1", "-i", base, "-t", "0.5", "-r", "24", "-pix_fmt", "yuv420p", vid])
        run([sys.executable, f"{TOOLS}/video_restore.py", "trim", vid, f"{tmp}/trim.mp4", "--start", "0.0", "--end", "0.3"])
        run([sys.executable, f"{TOOLS}/video_restore.py", "propagate", f"{tmp}/trim.mp4", blended, f"{tmp}/prop.mp4", "--size", "320x200", "--crf", "16"])

    print("\nALL SYNTHETIC TOOL TESTS PASSED!")


if __name__ == "__main__":
    main()
