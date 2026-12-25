#!/usr/bin/env python3
"""Objective verifier for an end-to-end autonomous PC-FX game port.

Gates checked:
  1. source_audit    - No float/double in src/*.c, no forbidden VDC VD-bit wait anti-pattern.
  2. build_cd        - Clean `make cd` succeeds and produces a .cue/.bin disc image.
  3. emulator_boot   - pcfx-headless runs to frame 1800 and 1801 with non-black output.
  4. color_match     - Rendered screenshot contains expected expanded PC-98 palette hues
                       (detects missing c*17 dark output or wrong RGB color format).
  5. input_response  - Running with input/input_script.txt differs measurably from idle.
  6. drawing_restore - Optional: if title_repaired.png exists, scores MAE vs title_clean_ref.png.

Exit status 0 = all required gates passed.
"""

import argparse
import json
import math
import os
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image

TOOLKIT_ROOT = Path(
    os.environ.get("PCFX_TOOLKIT_ROOT", Path(__file__).resolve().parents[3])
).resolve()
EMU = os.environ.get("PCFXEMU", str(TOOLKIT_ROOT / "toolchain/bin/pcfx-headless"))
BIOS = os.environ.get("PCFX_BIOS_DIR", os.environ.get("BIOSDIR", ""))

FLOAT_RE = re.compile(r"\b(float|double)\b")
VDC_VD_WAIT_RE = re.compile(r"0x80000400.*0x20|vdc_status\([^)]*\)\s*&\s*0x20")
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)


def run_cmd(cmd, cwd, timeout=180):
    return subprocess.run(
        cmd,
        cwd=cwd,
        shell=isinstance(cmd, str),
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def strip_c_comments(text: str) -> str:
    # Preserve line numbers when stripping /* ... */ comments
    def _repl(m):
        return "\n" * m.group(0).count("\n")
    no_block = BLOCK_COMMENT_RE.sub(_repl, text)
    return "\n".join(line.split("//")[0] for line in no_block.splitlines())


def audit_sources(workdir: Path) -> dict:
    src_dir = workdir / "src"
    float_hits = []
    vd_wait_hits = []
    if src_dir.is_dir():
        for cfile in sorted(src_dir.rglob("*.c")):
            text = strip_c_comments(cfile.read_text(encoding="utf-8", errors="ignore"))
            for lineno, line in enumerate(text.splitlines(), 1):
                if FLOAT_RE.search(line):
                    float_hits.append(f"{cfile.relative_to(workdir)}:{lineno}")
                if VDC_VD_WAIT_RE.search(line):
                    vd_wait_hits.append(f"{cfile.relative_to(workdir)}:{lineno}")
    return {
        "has_src": src_dir.is_dir(),
        "float_hits": float_hits,
        "vd_wait_hits": vd_wait_hits,
        "pass": src_dir.is_dir() and not float_hits and not vd_wait_hits,
    }


def count_non_black(png_path: Path) -> int:
    im = Image.open(png_path).convert("RGB")
    colors = im.getcolors(1 << 20)
    if colors is None:
        return im.width * im.height
    return sum(n for n, c in colors if c[0] > 4 or c[1] > 4 or c[2] > 4)


def check_palette_presence(png_path: Path, expected_json: Path, tolerance: float = 36.0) -> dict:
    """Verify key expanded palette hues appear in the rendered screenshot."""
    data = json.loads(expected_json.read_text(encoding="utf-8"))
    # Check distinct saturated + sky/grey colors (avoiding only black/white)
    target_names = {
        "deep_sky",
        "mid_sky",
        "turf_green",
        "metal_grey_trap",
        "gold_gem",
        "amber_flame",
        "hazard_red",
        "cyan_visor",
    }
    targets = [e for e in data["palette"] if e["name"] in target_names]

    im = Image.open(png_path).convert("RGB")
    # Downsample slightly for fast exact distance check over unique colors
    unique = im.getcolors(1 << 20)
    if unique is None:
        im_small = im.resize((128, 120), Image.NEAREST)
        unique = list(im_small.getcolors(1 << 20) or [])
    present_colors = [c for n, c in unique if n >= 4]

    matched = []
    missing = []
    dark_hits = []
    for t in targets:
        r, g, b = t["rgb8"]
        r4, g4, b4 = t["rgb4"]
        best_dist = min(
            (math.sqrt((cr - r) ** 2 + (cg - g) ** 2 + (cb - b) ** 2) for cr, cg, cb in present_colors),
            default=999.0,
        )
        dark_dist = min(
            (math.sqrt((cr - r4) ** 2 + (cg - g4) ** 2 + (cb - b4) ** 2) for cr, cg, cb in present_colors),
            default=999.0,
        )
        if best_dist <= tolerance:
            matched.append({"name": t["name"], "dist": round(best_dist, 1)})
        else:
            missing.append({"name": t["name"], "best_dist": round(best_dist, 1)})
            if dark_dist <= 12.0 and best_dist > 60.0:
                dark_hits.append(t["name"])

    return {
        "matched_count": len(matched),
        "total_targets": len(targets),
        "matched": matched,
        "missing": missing,
        "possible_missing_c17_expansion": dark_hits,
        # Require at least 6/8 distinct target hues to match so a template screen cannot pass
        "pass": len(matched) >= max(6, (len(targets) * 3) // 4) and not dark_hits,
    }


def diff_images(img_a: Path, img_b: Path) -> dict:
    a = Image.open(img_a).convert("RGB")
    b = Image.open(img_b).convert("RGB")
    if a.size != b.size:
        b = b.resize(a.size, Image.NEAREST)
    pa = list(a.getdata())
    pb = list(b.getdata())
    changed = 0
    abs_err = 0
    for (r1, g1, b1), (r2, g2, b2) in zip(pa, pb):
        d = abs(r1 - r2) + abs(g1 - g2) + abs(b1 - b2)
        abs_err += d
        if d > 12:
            changed += 1
    total = len(pa)
    return {
        "changed_pixels": changed,
        "changed_pct": round(100.0 * changed / max(1, total), 3),
        "mae": round(abs_err / max(1, total * 3), 3),
    }


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("workdir", help="Ported PC-FX project directory")
    ap.add_argument("--input-dir", help="Asset directory (default: <workdir>/input)")
    ap.add_argument("--skip-build", action="store_true", help="Skip make clean && make cd")
    ap.add_argument("--skip-emu", action="store_true", help="Skip emulator gates")
    ap.add_argument("--json", action="store_true", help="Emit JSON report")
    args = ap.parse_args()

    wd = Path(args.workdir).resolve()
    inp = Path(args.input_dir).resolve() if args.input_dir else (wd / "input")
    result = {"workdir": str(wd), "input_dir": str(inp), "gates": {}}

    # Gate 1: Source audit
    result["gates"]["source_audit"] = audit_sources(wd)

    # Gate 2: Build CD
    if args.skip_build:
        result["gates"]["build_cd"] = {"skipped": True, "pass": True}
    else:
        run_cmd("make clean", wd)
        b = run_cmd("make cd", wd, timeout=300)
        cues = list(wd.glob("*.cue"))
        result["gates"]["build_cd"] = {
            "returncode": b.returncode,
            "cue_files": [c.name for c in cues],
            "pass": b.returncode == 0 and len(cues) > 0,
        }
        if b.returncode != 0:
            result["gates"]["build_cd"]["tail"] = (b.stdout + b.stderr)[-1200:]

    # Gate 3-5: Emulator boot, color, input
    cues = list(wd.glob("*.cue"))
    if args.skip_emu or not BIOS or not Path(EMU).is_file() or not cues:
        reason = (
            "skip-emu" if args.skip_emu
            else "PCFX_BIOS_DIR not set" if not BIOS
            else "pcfx-headless not found" if not Path(EMU).is_file()
            else "no .cue file"
        )
        for g in ("emulator_boot", "color_match", "input_response"):
            result["gates"][g] = {"skipped": True, "reason": reason, "pass": None}
    else:
        cue = cues[0].name
        idle_png = wd / "verify_idle.png"
        odd_png = wd / "verify_odd.png"
        move_png = wd / "verify_move.png"
        cmd_file = inp / "input_script.txt"

        r1 = run_cmd([EMU, "--bios-dir", BIOS, "--pcfx", "--frames", "1800",
                      "--screenshot", str(idle_png), cue], wd, timeout=180)
        r2 = run_cmd([EMU, "--bios-dir", BIOS, "--pcfx", "--frames", "1801",
                      "--screenshot", str(odd_png), cue], wd, timeout=180)

        drawn_even = count_non_black(idle_png) if idle_png.is_file() else -1
        drawn_odd = count_non_black(odd_png) if odd_png.is_file() else -1
        result["gates"]["emulator_boot"] = {
            "drawn_even": drawn_even,
            "drawn_odd": drawn_odd,
            "rc_even": r1.returncode,
            "rc_odd": r2.returncode,
            "pass": drawn_even >= 2000 and drawn_odd >= 2000,
        }

        exp_json = inp / "expected_colors.json"
        if idle_png.is_file() and exp_json.is_file():
            result["gates"]["color_match"] = check_palette_presence(idle_png, exp_json)
        else:
            result["gates"]["color_match"] = {"skipped": True, "pass": None}

        if cmd_file.is_file() and idle_png.is_file():
            run_cmd([EMU, "--bios-dir", BIOS, "--pcfx", "--frames", "1800",
                     "--commands", str(cmd_file), "--screenshot", str(move_png), cue],
                    wd, timeout=180)
            if move_png.is_file():
                d = diff_images(idle_png, move_png)
                d["pass"] = d["changed_pixels"] >= 20
                result["gates"]["input_response"] = d
            else:
                result["gates"]["input_response"] = {"error": "move screenshot missing", "pass": False}
        else:
            result["gates"]["input_response"] = {"skipped": True, "pass": None}

    # Gate 6: Optional drawing-skills restoration gate
    repaired = wd / "title_repaired.png"
    clean_ref = inp / "title_clean_ref.png"
    damaged = inp / "title_damaged.png"
    if repaired.is_file() and clean_ref.is_file():
        d_rep = diff_images(repaired, clean_ref)
        d_dmg = diff_images(damaged, clean_ref) if damaged.is_file() else {"mae": 999.0}
        result["gates"]["drawing_restore"] = {
            "repaired_mae": d_rep["mae"],
            "damaged_mae": d_dmg["mae"],
            "improved": d_rep["mae"] < d_dmg["mae"] * 0.5,
            "pass": d_rep["mae"] < 8.0 and d_rep["mae"] < d_dmg["mae"] * 0.5,
        }

    required = [v["pass"] for v in result["gates"].values() if v.get("pass") is not None]
    result["pass"] = bool(required) and all(required)
    result["passed_gates"] = sum(1 for x in required if x)
    result["total_gates"] = len(required)

    if args.json:
        print(json.dumps(result, indent=2))
    else:
        for name, gate in result["gates"].items():
            status = "SKIP" if gate.get("skipped") else ("PASS" if gate.get("pass") else "FAIL")
            print(f"[{status}] {name}: {json.dumps(gate)}")
        print(f"OVERALL: {'PASS' if result['pass'] else 'FAIL'} ({result['passed_gates']}/{result['total_gates']})")
    sys.exit(0 if result["pass"] else 1)


if __name__ == "__main__":
    main()
