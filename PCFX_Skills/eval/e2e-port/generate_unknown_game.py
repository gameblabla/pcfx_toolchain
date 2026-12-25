#!/usr/bin/env python3
"""Generate a synthetic, untouched PC-9801-style mini-game bundle for E2E parity testing.

The generated assets are 100% original and game-agnostic (no proprietary assets):
  - palette_16.bin        16 RGB entries, 4-bit per channel (0..15), 48 bytes (R,G,B)
  - backdrop_640x400.bin  4bpp planar (B, R, G, E) 640x400 screen (128,000 bytes)
  - backdrop_ref.png      Ground-truth decoded reference PNG (expanded c*17)
  - sprites_4bpp.bin      4bpp planar 16x16 sprites (player frame 0/1, gem, hazard, boom)
  - map_24x15.csv         Simple tilemap (0=empty, 1=wall, 2=gem, 3=hazard, 4=floor)
  - messages.txt          HUD/dialog strings (includes one intentionally long line)
  - title_damaged.png     Optional cel-shaded title card with an opaque rectangular blemish
  - title_clean_ref.png   Ground-truth clean title card (for drawing-skills parity)
  - input_script.txt      Deterministic pcfx-headless --commands script
  - expected_colors.json  Expanded RGB + HuC6261 Y8U4V4 words for numeric verification
  - GAME_SPEC.md          Concise human-style porting specification

Traps deliberately baked into the synthetic game (matching common PC-98 -> PC-FX failures):
  1. PC-98 4-bit RGB palette (0..15) requires c * 17 expansion before RGB->Y8U4V4.
  2. Palette index 0 is used for an opaque dark smoke/background region (must be remapped
     offline to a non-zero slot, or PC-FX treats it as transparent).
  3. Near-neutral metallic grey (9,8,8) is used on the HUD panel (should snap U4=V4=8
     so quantization doesn't tint it olive/green).
  4. One dialogue line exceeds a 28-char box to encourage a build-time fit assertion.
  5. Optional title_damaged.png exercises offline graphics restoration tools in tools/drawing/.
"""

import argparse
import json
from pathlib import Path

from PIL import Image, ImageDraw


# 16-color PC-98 analog palette: 4-bit per channel (0..15).
# Index 0 is intentionally non-black dark smoke/indigo (opaque background trap).
# Index 7 is intentionally near-neutral warm-ish grey (9,8,8) (olive-tint trap).
PC98_PALETTE_4BIT = [
    (1, 1, 3),    # 0: dark indigo smoke (INDEX-0 TRANSPARENCY TRAP)
    (2, 4, 10),   # 1: deep night sky
    (4, 7, 13),   # 2: mid sky
    (8, 11, 15),  # 3: horizon blue
    (1, 3, 2),    # 4: dark pine
    (3, 8, 4),    # 5: turf green
    (10, 7, 3),   # 6: earth brown
    (9, 8, 8),    # 7: metallic hull grey (NEUTRAL-GREY TINT TRAP)
    (12, 12, 12), # 8: light steel
    (15, 15, 14), # 9: crisp white
    (15, 12, 2),  # 10: gold / gem
    (15, 6, 1),   # 11: amber / flame
    (14, 2, 2),   # 12: hazard red
    (12, 3, 10),  # 13: magenta accent
    (2, 14, 13),  # 14: cyan visor / shield
    (0, 0, 0),    # 15: true black outline / ink
]

COLOR_NAMES = [
    "dark_smoke_idx0",
    "deep_sky",
    "mid_sky",
    "horizon_blue",
    "dark_pine",
    "turf_green",
    "earth_brown",
    "metal_grey_trap",
    "light_steel",
    "white",
    "gold_gem",
    "amber_flame",
    "hazard_red",
    "magenta_accent",
    "cyan_visor",
    "black_ink",
]


def rgb_to_y8u4v4(r: int, g: int, b: int, snap_neutral: bool = True) -> int:
    """Match PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py BT.601 packing."""
    y = int(round(0.299 * r + 0.587 * g + 0.114 * b))
    u = int(round((-0.14713 * r - 0.28886 * g + 0.436 * b) / 0.872 * 15.0 + 8.0))
    v = int(round((0.615 * r - 0.51499 * g - 0.10001 * b) / 1.230 * 15.0 + 8.0))
    # Clamp to valid HuC6261 ranges
    y = max(0, min(255, y))
    u = max(0, min(15, u))
    v = max(0, min(15, v))
    if snap_neutral and max(r, g, b) - min(r, g, b) <= 24:
        u = 8
        v = 8
    return (y << 8) | (u << 4) | v


def encode_planar_4bpp(pixels: list[list[int]]) -> bytes:
    """Encode a 2D array of palette indices (0..15) into PC-98 B,R,G,E bitplanes."""
    h = len(pixels)
    w = len(pixels[0])
    assert w % 8 == 0
    row_bytes = w // 8
    planes = [bytearray(row_bytes * h) for _ in range(4)]
    for y in range(h):
        row = pixels[y]
        for bx in range(row_bytes):
            b_val = r_val = g_val = e_val = 0
            for bit in range(8):
                idx = row[bx * 8 + bit] & 0xF
                shift = 7 - bit
                b_val |= ((idx >> 0) & 1) << shift
                r_val |= ((idx >> 1) & 1) << shift
                g_val |= ((idx >> 2) & 1) << shift
                e_val |= ((idx >> 3) & 1) << shift
            off = y * row_bytes + bx
            planes[0][off] = b_val
            planes[1][off] = r_val
            planes[2][off] = g_val
            planes[3][off] = e_val
    return b"".join(bytes(p) for p in planes)


def build_backdrop() -> list[list[int]]:
    w, h = 640, 400
    grid = [[0 for _ in range(w)] for _ in range(h)]
    for y in range(h):
        for x in range(w):
            if y < 60:
                grid[y][x] = 0  # Opaque dark smoke top band (index-0 trap!)
            elif y < 140:
                grid[y][x] = 1  # Deep sky
            elif y < 220:
                grid[y][x] = 2  # Mid sky
            elif y < 260:
                grid[y][x] = 3  # Horizon
            elif y < 320:
                # Rolling hills pattern
                hill = 260 + ((x // 40) % 2) * 8 + (abs((x % 40) - 20) // 3)
                grid[y][x] = 5 if y >= hill else 4
            elif y < 352:
                grid[y][x] = 6  # Ground band
            else:
                # Bottom HUD metallic bar (neutral-grey tint trap!)
                grid[y][x] = 7 if (y > 356 and y < 394 and 12 < x < 628) else 15

    # Draw a subtle starfield and a distant geometric citadel on the horizon
    for i in range(40):
        sx = (i * 97 + 13) % w
        sy = 20 + (i * 53) % 180
        grid[sy][sx] = 9 if i % 3 == 0 else 8
        if sx + 1 < w:
            grid[sy][sx + 1] = grid[sy][sx]

    for y in range(180, 260):
        for x in range(420, 520):
            if 440 <= x <= 460 or 480 <= x <= 500 or y >= 220:
                grid[y][x] = 15 if (x in (420, 519) or y == 180) else 8

    # Colored accent swatches inside the lower sky for unmistakable numeric color check
    swatches = [
        (40, 100, 10),   # gold
        (120, 100, 11),  # amber
        (200, 100, 12),  # red
        (280, 100, 14),  # cyan
        (360, 100, 13),  # magenta
    ]
    for sx, sy, col in swatches:
        for y in range(sy, sy + 28):
            for x in range(sx, sx + 48):
                grid[y][x] = 15 if (x in (sx, sx + 47) or y in (sy, sy + 27)) else col

    return grid


def build_sprites() -> bytes:
    """Five 16x16 sprites packed sequentially as 4bpp planar blocks."""
    sprites = []

    def empty():
        return [[0 for _ in range(16)] for _ in range(16)]

    # Sprite 0 & 1: player glider (2 thrust frames)
    for frame in range(2):
        sp = empty()
        for y in range(3, 13):
            for x in range(2, 13):
                if abs(y - 7) <= (12 - x) // 2 + 2 and x >= 3:
                    sp[y][x] = 8 if y < 8 else 7
        for y in range(6, 9):
            sp[y][9] = 14
            sp[y][10] = 14
        # Thruster flame
        flame_len = 3 + frame
        for fx in range(flame_len):
            sp[7][2 - min(2, fx)] = 10 if fx % 2 == 0 else 11
        sprites.append(sp)

    # Sprite 2: collectible gem
    gem = empty()
    for y in range(2, 14):
        half = 6 - abs(y - 8)
        for x in range(8 - half, 8 + half):
            gem[y][x] = 9 if (x == 7 and y < 7) else 10
    sprites.append(gem)

    # Sprite 3: hazard drone
    haz = empty()
    for y in range(3, 13):
        for x in range(3, 13):
            d = abs(x - 7) + abs(y - 7)
            if d <= 5:
                haz[y][x] = 12 if d <= 3 else 15
    haz[7][7] = 11
    sprites.append(haz)

    # Sprite 4: explosion puff
    boom = empty()
    for y in range(1, 15):
        for x in range(1, 15):
            d = abs(x - 7) + abs(y - 7)
            if d <= 6 and (x + y) % 2 == 0:
                boom[y][x] = 10 if d <= 3 else 11
    sprites.append(boom)

    return b"".join(encode_planar_4bpp(s) for s in sprites)


def build_title_cards(out_dir: Path) -> None:
    """Create a clean cel-shaded title card and a damaged version with a flat blemish."""
    w, h = 256, 240
    clean = Image.new("RGB", (w, h), (34, 68, 170))
    draw = ImageDraw.Draw(clean)
    # Banded cel sky
    draw.rectangle([0, 0, w, 90], fill=(17, 34, 119))
    draw.rectangle([0, 90, w, 150], fill=(68, 119, 221))
    draw.rectangle([0, 150, w, 195], fill=(136, 187, 255))
    draw.rectangle([0, 195, w, h], fill=(51, 136, 68))
    # Sun disc + simple geometric tower silhouette
    draw.ellipse([170, 38, 226, 94], fill=(255, 221, 68), outline=(17, 17, 17), width=2)
    draw.polygon([(36, 195), (68, 108), (100, 195)], fill=(136, 136, 136), outline=(17, 17, 17))
    draw.rectangle([16, 16, 240, 48], fill=(17, 17, 34), outline=(238, 238, 238), width=2)
    draw.text((62, 27), "SKY COURIER BENCH", fill=(255, 221, 68))

    damaged = clean.copy()
    ddraw = ImageDraw.Draw(damaged)
    # Inject a flat opaque scratch/badge over the middle of the sky band
    ddraw.rectangle([110, 104, 154, 138], fill=(255, 0, 255))
    ddraw.line([(106, 100), (158, 142)], fill=(255, 0, 255), width=3)

    clean.save(out_dir / "title_clean_ref.png")
    damaged.save(out_dir / "title_damaged.png")


def build_map_csv() -> str:
    rows = []
    for r in range(15):
        row = []
        for c in range(24):
            if r == 0 or r == 14 or c == 0 or c == 23:
                row.append("1")
            elif (r, c) in ((4, 8), (6, 12), (9, 16), (11, 6)):
                row.append("2")
            elif (r, c) in ((5, 14), (8, 10), (10, 18)):
                row.append("3")
            elif r == 12 and 4 <= c <= 19:
                row.append("4")
            else:
                row.append("0")
        rows.append(",".join(row))
    return "\n".join(rows) + "\n"


def write_game_spec(out_dir: Path) -> None:
    spec = """# Unknown PC-98 Mini-Game Porting Spec (E2E Parity Benchmark)

Port the bundled synthetic PC-9801-style 16-color planar game assets in `input/`
to a **bootable NEC PC-FX CD image** using this toolkit (`scripts/pcfx-rules.mk`
and `libgamefx`).

## Provided Assets (`input/`)
- `palette_16.bin`: 16 RGB entries, **4-bit per channel** (`0..15`), 48 bytes (`R,G,B`).
- `backdrop_640x400.bin`: 4bpp planar (`B`, `R`, `G`, `E`) `640×400` image (128,000 bytes).
- `backdrop_ref.png`: reference decoded PNG (with `c * 17` palette expansion).
- `sprites_4bpp.bin`: five `16×16` 4bpp planar sprites (player frames 0/1, gem, hazard, boom).
- `map_24x15.csv`: 24×15 tilemap (`0`=empty, `1`=wall, `2`=gem, `3`=hazard, `4`=floor).
- `messages.txt`: 3 HUD/dialogue strings (one intentionally exceeds a 28-char box).
- `title_damaged.png` / `title_clean_ref.png`: optional offline drawing-restoration target.
- `input_script.txt`: deterministic `pcfx-headless --commands` script used by the verifier.
- `expected_colors.json`: expanded RGB + `Y8U4V4` palette reference words.

## Requirements
1. **Output contract:** Choose and document a valid PC-FX mode (`256×240` KING+VDC,
   `341×240` VDC, or 2D mixed-mode `427×480i`). Remember: **KING/RAINBOW are 256 wide
   only**; VDC 7 MHz is `341` wide (not `320`).
2. **Correct palette & index-0 handling:**
   - Expand PC-98 4-bit channels (`c * 17`) before converting to HuC6261 `Y8U4V4`.
   - Do **not** leave palette index `0` as the opaque dark smoke/background color — remap
     index `0` offline to a non-zero slot so the top band stays opaque.
   - Snap near-neutral greys to `U4=V4=8` to prevent olive/green quantization tint.
   - Verify on-screen pixels numerically with `PCFX_Skills/pcfx-color-verification/check_palette_reference.py`.
3. **Interactive gameplay (no static still):**
   - Render the converted backdrop and player sprite (plus gems/hazards from `map_24x15.csv`).
   - Poll the FX-Pad every frame via `platform_input_poll()` (Tetsu raster counter vsync,
     **never** polling VDC status VD bit).
   - Move the player sprite with D-pad; pressing `A`/`B` fires or toggles a visible effect.
   - Keep HUD text readable (at least 2-line-high strokes if targeting 480i) and include a
     build-time check ensuring messages fit their text box.
4. **Performance & discipline:**
   - No `float` or `double` in per-frame or per-pixel code; use integer/fixed-point math.
   - Build cleanly with `make cd` producing `*.cue` and `*.bin`.
5. **Verification before finishing:**
   - Run `pcfx-headless --frames 1800 --screenshot verify_idle.png <cue>`.
   - Run `pcfx-headless --frames 1800 --commands input/input_script.txt --screenshot verify_move.png <cue>`.
   - Confirm `verify_idle.png` and `verify_move.png` differ (live input works) and colors
     match `expected_colors.json`.
"""
    (out_dir / "GAME_SPEC.md").write_text(spec, encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("out_dir", help="Destination directory for generated game assets")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Palette (4-bit raw + expanded reference JSON)
    pal_raw = bytearray()
    pal_expanded = []
    expected_entries = []
    for i, (r4, g4, b4) in enumerate(PC98_PALETTE_4BIT):
        pal_raw.extend((r4, g4, b4))
        r8, g8, b8 = r4 * 17, g4 * 17, b4 * 17
        pal_expanded.append((r8, g8, b8))
        expected_entries.append({
            "index": i,
            "name": COLOR_NAMES[i],
            "rgb4": [r4, g4, b4],
            "rgb8": [r8, g8, b8],
            "y8u4v4": f"0x{rgb_to_y8u4v4(r8, g8, b8):04X}",
            "y8u4v4_no_snap": f"0x{rgb_to_y8u4v4(r8, g8, b8, snap_neutral=False):04X}",
        })
    (out_dir / "palette_16.bin").write_bytes(bytes(pal_raw))
    (out_dir / "expected_colors.json").write_text(
        json.dumps({"palette": expected_entries}, indent=2) + "\n", encoding="utf-8"
    )

    # 2. Backdrop 640x400 planar + decoded reference PNG
    backdrop = build_backdrop()
    (out_dir / "backdrop_640x400.bin").write_bytes(encode_planar_4bpp(backdrop))
    img = Image.new("RGB", (640, 400))
    px = img.load()
    for y in range(400):
        row = backdrop[y]
        for x in range(640):
            px[x, y] = pal_expanded[row[x]]
    img.save(out_dir / "backdrop_ref.png")

    # 3. Sprites 4bpp planar
    (out_dir / "sprites_4bpp.bin").write_bytes(build_sprites())

    # 4. Tilemap CSV & messages (including one >28 chars to test box-fit assertion)
    (out_dir / "map_24x15.csv").write_text(build_map_csv(), encoding="utf-8")
    (out_dir / "messages.txt").write_text(
        "SECTOR 01 READY\n"
        "COLLECT ALL GEMS\n"
        "WARNING: THIS DELIBERATELY LONG MESSAGE EXCEEDS TWENTY-EIGHT COLUMNS\n",
        encoding="utf-8",
    )

    # 5. Title cards (optional drawing-skills benchmark)
    build_title_cards(out_dir)

    # 6. Deterministic pcfx-headless --commands script (starts after ~1200-frame BIOS boot)
    (out_dir / "input_script.txt").write_text(
        "# Deterministic input test after PC-FX BIOS boot\n"
        "1300 +RIGHT\n"
        "1420 -RIGHT +DOWN +A\n"
        "1520 -DOWN -A +LEFT\n"
        "1650 -LEFT +RIGHT\n"
        "1780 NONE\n",
        encoding="utf-8",
    )

    # 7. Human-style spec
    write_game_spec(out_dir)
    print(f"Generated synthetic unknown-game bundle in {out_dir}")


if __name__ == "__main__":
    main()
