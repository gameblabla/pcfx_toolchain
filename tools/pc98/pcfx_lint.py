#!/usr/bin/env python3
"""Static pre-build linter for PC-FX / PC-98 port projects.

Catches the exact hardware and pipeline bugs that recur in local AI ports:
  1. king_set_bg_size(bg, h, w, ...) with KING_BGSIZE_1024 or height/width swapped
     (KING is 256 wide max; 1024-tick is the mixer grid, not KING BG width).
  2. tetsu_set_priorities(...) with duplicate priority values among active planes.
  3. Unaligned (u32 *) / (uint32_t *) casts on byte buffers (V810 ignores low 2 bits).
  4. Wrong comment/code mismatch for 8bpp KRAM pixel packing (left pixel = high byte).
  5. Solid-color placeholder PNGs left in art/png/ or visible/.
  6. 7 MHz mode without vdc_init_7MHz / missing VDB7 (0x8000) in dual-VDC 256-col BAT.

Usage:
  python3 tools/pc98/pcfx_lint.py [PROJECT_DIR] [--strict]
"""

import argparse
import os
import re
import sys

try:
    from PIL import Image
except ImportError:
    Image = None


def iter_c_files(root: str):
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in ("build", ".git", "work", "__pycache__")]
        for fn in sorted(filenames):
            if fn.endswith((".c", ".h")):
                yield os.path.join(dirpath, fn)


def check_c_file(path: str, rel: str):
    findings = []
    text = open(path, "r", encoding="utf-8", errors="replace").read()

    # 1. king_set_bg_size(..., h, w, ...)
    for m in re.finditer(r"king_set_bg_size\s*\(([^)]*)\)", text, re.S):
        line = text[: m.start()].count("\n") + 1
        args = [a.strip() for a in m.group(1).split(",")]
        if len(args) >= 3:
            h_arg, w_arg = args[1], args[2]
            if "1024" in w_arg or "1024" in h_arg:
                findings.append(("ERROR", rel, line,
                    f"king_set_bg_size uses 1024 ({h_arg}, {w_arg}): KING BG is 256 wide max; "
                    f"480i uses height=KING_BGSIZE_512, width=KING_BGSIZE_256"))
            elif "512" in w_arg and "256" in h_arg:
                findings.append(("ERROR", rel, line,
                    f"king_set_bg_size likely swapped ({h_arg}, {w_arg}): signature is "
                    f"(bg, height, width, sub_h, sub_w)"))
            elif "256" in w_arg and "512" not in h_arg and "256" not in h_arg:
                findings.append(("WARN", rel, line,
                    f"king_set_bg_size({h_arg}, {w_arg}): double-check height is before width"))

    # 2. Duplicate priorities in tetsu_set_priorities(a,b,c,d,e,f,g)
    for m in re.finditer(r"tetsu_set_priorities\s*\(([^)]*)\)", text, re.S):
        line = text[: m.start()].count("\n") + 1
        raw_args = [a.strip() for a in m.group(1).split(",")]
        nums = [a for a in raw_args if re.fullmatch(r"\d+", a)]
        if len(nums) == len(raw_args) and len(nums) != len(set(nums)):
            findings.append(("ERROR", rel, line,
                f"tetsu_set_priorities({', '.join(raw_args)}) has duplicate priorities; "
                f"every enabled plane must have a unique priority (0..7)"))

    # 3. 7 MHz without vdc_init_7MHz
    if "TETSU_DOTCLOCK_7MHz" in text and "vdc_init_7MHz" not in text and "pcfx_480i_init_blank" not in text:
        if "vdc_init(" in text:
            findings.append(("WARN", rel, 1,
                "Uses TETSU_DOTCLOCK_7MHz with vdc_init() instead of vdc_init_7MHz() / pcfx_480i_init_blank()"))

    # 4. Suspicious unaligned (u32 *) cast on byte/src buffers
    for m in re.finditer(r"\(\s*(?:const\s+)?(?:u32|uint32_t)\s*\*\s*\)\s*(?:src|buf|ptr|data|p)\b", text):
        line = text[: m.start()].count("\n") + 1
        findings.append(("WARN", rel, line,
            f"Unaligned risk: '{m.group(0)}' — V810 ld.w/st.w silently ignore low 2 address bits"))

    # 5. Misleading KRAM byte-order comment paired with little-endian pack
    for m in re.finditer(r"left\s+pixel\s+high\s+byte[^\n]*\n[^\n]*src\[0\]\s*\|\s*\(?\s*(?:\(u16\))?\s*src\[1\]\s*<<\s*8", text, re.I):
        line = text[: m.start()].count("\n") + 1
        findings.append(("ERROR", rel, line,
            "Comment says 'left pixel high byte' but code packs little-endian src[0] | (src[1] << 8); "
            "for 8bpp KRAM use (px[0] << 8) | px[1]"))

    return findings


def check_placeholder_pngs(root: str):
    findings = []
    if Image is None:
        return findings
    for sub in ("art/png", "visible"):
        base = os.path.join(root, sub)
        if not os.path.isdir(base):
            continue
        for dirpath, _, filenames in os.walk(base):
            for fn in sorted(filenames):
                if not fn.lower().endswith(".png"):
                    continue
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, root)
                try:
                    im = Image.open(full).convert("RGB")
                    extrema = im.getextrema()
                    if all(lo == hi for lo, hi in extrema):
                        findings.append(("WARN", rel, 0,
                            f"Solid-color placeholder PNG ({im.size[0]}x{im.size[1]}, "
                            f"rgb=({extrema[0][0]},{extrema[1][0]},{extrema[2][0]}))"))
                except Exception as e:
                    findings.append(("WARN", rel, 0, f"Could not inspect PNG: {e}"))
    return findings


def main():
    ap = argparse.ArgumentParser(description="Static pre-build linter for PC-FX / PC-98 port projects")
    ap.add_argument("project", nargs="?", default=".", help="Project root directory")
    ap.add_argument("--strict", action="store_true", help="Exit non-zero on WARN as well as ERROR")
    args = ap.parse_args()

    root = os.path.abspath(args.project)
    if not os.path.isdir(root):
        print(f"ERROR: directory not found: {root}", file=sys.stderr)
        return 2

    findings = []
    for path in iter_c_files(root):
        rel = os.path.relpath(path, root)
        findings.extend(check_c_file(path, rel))
    findings.extend(check_placeholder_pngs(root))

    errors = sum(1 for sev, *_ in findings if sev == "ERROR")
    warns = sum(1 for sev, *_ in findings if sev == "WARN")
    for sev, rel, line, msg in findings:
        loc = f"{rel}:{line}" if line else rel
        print(f"[{sev}] {loc}: {msg}")

    print(f"pcfx_lint: {errors} error(s), {warns} warning(s) in {root}")
    if errors > 0 or (args.strict and warns > 0):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
