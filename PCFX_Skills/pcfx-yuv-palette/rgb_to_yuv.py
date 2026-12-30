#!/usr/bin/env python3
"""RGB888 -> PC-FX HuC6261 Y8U4V4 palette word, and back.

This converter is bundled with the PC-FX skills. Keep it bit-exact if you
regenerate baked palettes, or colours will drift between tools and runtime.

    python3 rgb_to_yuv.py 255 0 0        -> one colour
    python3 rgb_to_yuv.py --table        -> a ready-to-paste 16-colour palette
    python3 rgb_to_yuv.py --check 0x4C6F -> is a word legal? (exit code 1 if one is not)
    python3 rgb_to_yuv.py --illegal ...  -> allow illegal colours, see below

LEGAL COLOURS ARE THE DEFAULT. A Y8U4V4 word can say a red, green or blue outside
0..255 (red 386). An LCD, an upscaler or an emulator clamps it; a console puts it into
its video signal as it is, and CRTs smear it over the neighbouring dots. So every word
made here has all three in 0..255. Illegal ones match some colours better on an LCD
(pale pinks, dark browns): ask for them with illegal=True, --illegal,
PCFX_ILLEGAL_COLORS=1 or `make ILLEGAL_COLORS=1`. That prints a warning.
"""
import functools
import os
import sys


def _tint(u, v):
    """What 8-bit U and V (128 = neutral) add to red, green and blue."""
    u, v = u - 128, v - 128
    return round(1.402 * v), round(-0.344136 * u - 0.714136 * v), round(1.772 * u)


def _y_range(u, v):
    """The least and the greatest Y that is legal with 8-bit U and V. least > greatest: none is."""
    t = _tint(u, v)
    return max(0, -min(t)), min(255, 255 - max(t))


def excess(word):
    """How far the furthest of red, green and blue is outside 0..255; 0: a legal word."""
    y = word >> 8 & 0xFF
    t = _tint(word & 0xF0, (word & 0xF) << 4)
    return max(0, y + max(t) - 255, -(y + min(t)))


_warned = False


def illegal_allowed(illegal=None):
    """The caller's choice, else PCFX_ILLEGAL_COLORS. Warns once if illegal colours are allowed."""
    global _warned
    if illegal is None:
        illegal = os.environ.get("PCFX_ILLEGAL_COLORS", "").strip().lower() not in ("", "0", "no", "off", "false")
    if illegal and not _warned:
        _warned = True
        print("WARNING: ILLEGAL COLORS ALLOWED (red, green or blue outside 0..255). For LCDs and "
              "upscalers only: CRTs smear them.", file=sys.stderr)
    return bool(illegal)


def yuv_to_rgb(word):
    """Exactly the reconstruction the hardware performs."""
    y = (word >> 8) & 0xFF
    u = (((word >> 4) & 0xF) << 4) - 128
    v = ((word & 0xF) << 4) - 128
    # full-range BT.601 (JPEG), as the console's DAC measures; lrint of the emulator = round here
    r = y + round(1.402 * v)
    g = y + round(-0.344136 * u - 0.714136 * v)
    b = y + round(1.772 * u)
    clamp = lambda c: 0 if c < 0 else (255 if c > 255 else c)
    return clamp(r), clamp(g), clamp(b)


def rgb_to_yuv(r, g, b, illegal=None):
    """The Y8U4V4 word for a colour: the closest one, or the closest legal one if that is
    illegal and illegal colours are not allowed (illegal=None: as PCFX_ILLEGAL_COLORS says)."""
    word = _closest(r, g, b)
    if excess(word) and not illegal_allowed(illegal):
        word = _closest_legal(r, g, b)
    return word


@functools.lru_cache(1 << 18)
def _closest_legal(r, g, b):
    """All U4, V4, each with the best Y it can legally have. A step of U or V is a tint of its own
    near black and white, so differences between the channels' errors count beside the errors:
    otherwise a pale blue becomes mint."""
    best_err, best = None, 0x0088
    for uv in range(256):
        lo, hi = _y_range(uv & 0xF0, (uv & 0xF) << 4)
        if lo > hi:
            continue
        ro, go, bo = _tint(uv & 0xF0, (uv & 0xF) << 4)
        y = min(hi, max(lo, round((2 * (r - ro) + 4 * (g - go) + (b - bo)) / 7)))
        dr, dg, db = y + ro - r, y + go - g, y + bo - b
        err = 2 * dr * dr + 4 * dg * dg + db * db + (dr - dg) ** 2 + (db - dg) ** 2
        if best_err is None or err < best_err:
            best_err, best = err, y << 8 | uv
    return best


def legal_pair(y0, y1, u, v, illegal=None):
    """Two dots of KING's 16M mode, 8 bits each, with the U and V they share. Averaging U and V over a
    hard edge makes illegal colours of two legal ones: takes the saturation and brightness that
    change the least of what is seen. -> y0, y1, u, v"""
    lo, hi = _y_range(u, v)
    if (lo <= min(y0, y1) and max(y0, y1) <= hi) or illegal_allowed(illegal):
        return y0, y1, u, v
    seen = [[min(255, max(0, y + t)) for t in _tint(u, v)] for y in (y0, y1)]
    best = None
    for part in range(17):
        nu, nv = 128 + round((u - 128) * part / 16), 128 + round((v - 128) * part / 16)
        lo, hi = _y_range(nu, nv)
        if lo > hi:
            continue
        t, err, ys = _tint(nu, nv), 0, []
        for y, was in zip((y0, y1), seen):
            y = min(hi, max(lo, y))
            ys.append(y)
            err += sum(k * (y + a - b) ** 2 for k, a, b in zip((2, 4, 1), t, was))
        if best is None or err < best[0]:
            best = err, (*ys, nu, nv)
    return best[1]


@functools.lru_cache(1 << 18)
def _closest(r, g, b):
    """Closest-representable Y8U4V4, seeded analytically then refined in a
    +/-3 window. `forbid_grey` stops saturated-but-dark colours collapsing to
    neutral grey, which is the single most common colour-quality complaint."""
    y0 = (77 * r + 150 * g + 29 * b) >> 8
    u4c = 8 + round((b - y0) / (1.772 * 16))
    v4c = 8 + round((r - y0) / (1.402 * 16))
    u4lo, u4hi = max(0, u4c - 3), min(15, u4c + 3)
    v4lo, v4hi = max(0, v4c - 3), min(15, v4c + 3)

    forbid_grey = (max(r, g, b) - min(r, g, b)) >= 8

    best_err, best = 1 << 30, (1, 8, 8)
    for u4 in range(u4lo, u4hi + 1):
        u = (u4 << 4) - 128
        for v4 in range(v4lo, v4hi + 1):
            if forbid_grey and u4 == 8 and v4 == 8:
                continue
            v = (v4 << 4) - 128
            ro = round(1.402 * v)
            go = round(-0.344136 * u - 0.714136 * v)
            bo = round(1.772 * u)
            # Best Y for this chroma, then score with a green-weighted metric
            # (the eye is most sensitive to green error).
            ysum = (r - ro) + (g - go) + (b - bo)
            # Y=0 with neutral chroma is exactly representable black
            # (0x0088 -> (0,0,0)), so the search must reach it. Flooring at 1
            # made every black pixel in the game encode as 0x0188 and display
            # as (1,1,1), which is off the reference's black by enough to fail
            # the HUD background coverage check.
            for y in range(max(0, ysum // 3 - 2), min(256, ysum // 3 + 3)):
                dr, dg, db = (y + ro) - r, (y + go) - g, (y + bo) - b
                err = 2 * dr * dr + 4 * dg * dg + db * db
                if err < best_err:
                    best_err, best = err, (y, u4, v4)
    y, u4, v4 = best
    return (y << 8) | (u4 << 4) | v4


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--illegal"]
    allow = illegal_allowed(True if len(args) < len(sys.argv) - 1 else None)
    if args[:1] == ["--check"] and len(args) > 1:
        bad = 0
        for a in args[1:]:
            w = int(a, 0)
            t = [(w >> 8) + x for x in _tint(w & 0xF0, (w & 0xF) << 4)]
            bad |= excess(w) > 0
            print("0x%04X  R %d G %d B %d  %s" % (w, *t, "ILLEGAL, %d outside 0..255; legal: 0x%04X"
                  % (excess(w), rgb_to_yuv(*yuv_to_rgb(w), illegal=False)) if excess(w) else "legal"))
        sys.exit(bad)
    elif args == ["--table"]:
        pal = [
            ("black",       0,   0,   0),
            ("dark grey",  64,  64,  64),
            ("grey",      128, 128, 128),
            ("light grey",192, 192, 192),
            ("white",     255, 255, 255),
            ("red",       255,   0,   0),
            ("dark red",  128,   0,   0),
            ("green",       0, 255,   0),
            ("dark green",  0, 128,   0),
            ("blue",        0,   0, 255),
            ("light blue",100, 160, 255),
            ("yellow",    255, 255,   0),
            ("orange",    255, 140,   0),
            ("magenta",   255,   0, 255),
            ("cyan",        0, 255, 255),
            ("brown",     140,  90,  40),
        ]
        for i, (name, r, g, b) in enumerate(pal):
            w = rgb_to_yuv(r, g, b, allow)
            rr, gg, bb = yuv_to_rgb(w)
            print("    tetsu_set_palette(%2d, 0x%04X);  /* %-10s "
                  "rgb(%3d,%3d,%3d) -> (%3d,%3d,%3d) */"
                  % (i, w, name, r, g, b, rr, gg, bb))
    elif len(args) == 3:
        r, g, b = (int(x) for x in args)
        w = rgb_to_yuv(r, g, b, allow)
        print("0x%04X  (reconstructs to %s)" % (w, yuv_to_rgb(w)))
    else:
        sys.exit(__doc__)
