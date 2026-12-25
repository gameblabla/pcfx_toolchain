#!/usr/bin/env python3
"""Offline visual inspection utility for iterative graphics editing.

Reproduces the crop/zoom/grid/side-by-side/alpha-chroma/diff inspection loop
used across the NightSlave restoration sessions.

Examples:
  img_inspect.py crop   in.png out.png --box 150,1120,450,250 --scale 3
  img_inspect.py grid   in.png out.png --box 150,1120,450,250 --step 50 --scale 2
  img_inspect.py compare before.png after.png out.png --box 150,1120,450,250 --scale 2
  img_inspect.py alpha  cutout.png out.png --bg cyan --scale 3
  img_inspect.py diff   before.png after.png out.png --gain 6
  img_inspect.py rotate in.png out.png --angle -62 --bg '#828282'
  img_inspect.py detect in.png --box 100,1080,560,340
  img_inspect.py ghost  in.png out.png --box 140,1110,470,270 --alpha 0.80
  img_inspect.py trace  in.png --box 204,1168,340,140 --patch-origin 150,1120 --alpha 0.80
"""
import argparse
import os
import sys
import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont


def ensure_parent(path: str):
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)


def parse_box(s: str):
    parts = [int(p.strip()) for p in s.split(",")]
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("box must be X,Y,W,H")
    return parts  # x, y, w, h


def crop_region(img: Image.Image, box):
    if not box:
        return img
    x, y, w, h = box
    return img.crop((x, y, x + w, y + h))


def upscale(img: Image.Image, scale: float, nearest: bool = True):
    if scale == 1:
        return img
    nw, nh = max(1, int(round(img.width * scale))), max(1, int(round(img.height * scale)))
    resample = Image.Resampling.NEAREST if nearest else Image.Resampling.BICUBIC
    return img.resize((nw, nh), resample)


def cmd_crop(args):
    im = Image.open(args.input).convert("RGBA")
    im = crop_region(im, args.box)
    im = upscale(im, args.scale, nearest=not args.smooth)
    ensure_parent(args.output)
    im.save(args.output)
    print(f"Saved crop {im.width}x{im.height} -> {args.output}")


def cmd_grid(args):
    im = Image.open(args.input).convert("RGB")
    ox, oy = (args.box[0], args.box[1]) if args.box else (0, 0)
    im = crop_region(im, args.box)
    im = upscale(im, args.scale, nearest=True)
    draw = ImageDraw.Draw(im, "RGBA")
    step = args.step
    sc = args.scale
    line_col = (255, 0, 255, 110)
    major_col = (255, 255, 0, 190)
    text_bg = (0, 0, 0, 180)
    text_col = (255, 255, 0, 255)

    w0 = im.width / sc
    h0 = im.height / sc
    x_start = int(np.ceil(ox / step) * step)
    y_start = int(np.ceil(oy / step) * step)

    for x in range(x_start, int(ox + w0) + 1, step):
        px = int(round((x - ox) * sc))
        col = major_col if (x % (step * 2) == 0) else line_col
        draw.line([(px, 0), (px, im.height)], fill=col, width=1)
        label = str(x)
        draw.rectangle([px + 1, 1, px + 1 + len(label) * 6 + 2, 13], fill=text_bg)
        draw.text((px + 2, 2), label, fill=text_col)

    for y in range(y_start, int(oy + h0) + 1, step):
        py = int(round((y - oy) * sc))
        col = major_col if (y % (step * 2) == 0) else line_col
        draw.line([(0, py), (im.width, py)], fill=col, width=1)
        label = str(y)
        draw.rectangle([1, py + 1, len(label) * 6 + 3, py + 13], fill=text_bg)
        draw.text((2, py + 2), label, fill=text_col)

    ensure_parent(args.output)
    im.save(args.output)
    print(f"Saved grid {im.width}x{im.height} (step={step}, origin={ox},{oy}) -> {args.output}")


def cmd_compare(args):
    a = crop_region(Image.open(args.before).convert("RGB"), args.box)
    b = crop_region(Image.open(args.after).convert("RGB"), args.box)
    a = upscale(a, args.scale, nearest=True)
    b = upscale(b, args.scale, nearest=True)
    gap = 6
    canvas = Image.new("RGB", (a.width + b.width + gap, max(a.height, b.height) + 22), (24, 24, 24))
    canvas.paste(a, (0, 22))
    canvas.paste(b, (a.width + gap, 22))
    draw = ImageDraw.Draw(canvas)
    draw.text((6, 5), "BEFORE", fill=(255, 200, 120))
    draw.text((a.width + gap + 6, 5), "AFTER", fill=(120, 255, 160))
    ensure_parent(args.output)
    canvas.save(args.output)
    print(f"Saved side-by-side compare {canvas.width}x{canvas.height} -> {args.output}")


def cmd_alpha(args):
    im = Image.open(args.input).convert("RGBA")
    im = crop_region(im, args.box)
    bg = Image.new("RGBA", im.size, args.bg)
    comp = Image.alpha_composite(bg, im).convert("RGB")
    comp = upscale(comp, args.scale, nearest=True)
    ensure_parent(args.output)
    comp.save(args.output)
    print(f"Saved alpha check on {args.bg} {comp.width}x{comp.height} -> {args.output}")


def cmd_diff(args):
    a = np.asarray(Image.open(args.before).convert("RGB"), dtype=np.float32)
    b = np.asarray(Image.open(args.after).convert("RGB"), dtype=np.float32)
    if a.shape != b.shape:
        sys.exit(f"Shape mismatch: {a.shape} vs {b.shape}")
    diff = np.abs(b - a)
    changed_mask = diff.max(axis=2) > 0
    pct = 100.0 * changed_mask.mean()
    ys, xs = np.where(changed_mask)
    bbox = (int(xs.min()), int(ys.min()), int(xs.max() - xs.min() + 1), int(ys.max() - ys.min() + 1)) if len(xs) else None
    vis = np.clip(diff * args.gain, 0, 255).astype(np.uint8)
    ensure_parent(args.output)
    Image.fromarray(vis).save(args.output)
    extra = ""
    if args.allow_box:
        ax, ay, aw, ah = args.allow_box
        allowed = np.zeros_like(changed_mask)
        allowed[max(0, ay):ay + ah, max(0, ax):ax + aw] = True
        leaked = int((changed_mask & ~allowed).sum())
        extra = f" outside_allow_box={leaked}"
    print(f"Changed pixels: {int(changed_mask.sum())} ({pct:.3f}%) bbox={bbox}{extra} -> {args.output}")


def cmd_detect(args):
    """Detect opaque or translucent bright/flat rectangular overlay boxes (censor masks)."""
    bgr = cv2.imread(args.input, cv2.IMREAD_COLOR)
    if bgr is None:
        sys.exit(f"Failed to read {args.input}")
    H, W = bgr.shape[:2]
    ox, oy, cw, ch = args.box if args.box else (0, 0, W, H)
    roi = bgr[oy:oy + ch, ox:ox + cw]
    gray = cv2.cvtColor(roi, cv2.COLOR_BGR2GRAY).astype(np.float32)
    sat = roi.max(axis=2).astype(np.float32) - roi.min(axis=2).astype(np.float32)

    # Candidate mask: high brightness + low saturation (catches both pure white and translucent white over skin/color)
    cand = ((gray >= args.luma_min) & (sat <= args.sat_max)).astype(np.uint8)
    # 1. Close thin 1-4px dark creases crossing a box (merges split halves of small censor rects)
    cand = cv2.morphologyEx(cand, cv2.MORPH_CLOSE, np.ones((5, 5), np.uint8))
    # 2. Open thin 1-6px bright water streaks touching a box so they don't bloat the bbox
    cand = cv2.morphologyEx(cand, cv2.MORPH_OPEN, np.ones((7, 7), np.uint8))
    n, _, stats, _ = cv2.connectedComponentsWithStats(cand, 8)
    found = []
    for i in range(1, n):
        rx, ry, rw, rh, area = [int(v) for v in stats[i]]
        if area < args.min_area or rw < args.min_side or rh < args.min_side:
            continue
        # Trim sparse edge rows/cols (< 50% fill) to tighten rectangle bounds
        sub_m = cand[ry:ry + rh, rx:rx + rw]
        row_ok = np.where(sub_m.mean(axis=1) >= 0.50)[0]
        col_ok = np.where(sub_m.mean(axis=0) >= 0.50)[0]
        if len(row_ok) >= args.min_side and len(col_ok) >= args.min_side:
            ry_t, ry_b = int(row_ok[0]), int(row_ok[-1]) + 1
            rx_l, rx_r = int(col_ok[0]), int(col_ok[-1]) + 1
            rx, ry, rw, rh = rx + rx_l, ry + ry_t, rx_r - rx_l, ry_b - ry_t
            area = int(cand[ry:ry + rh, rx:rx + rw].sum())
        fill_ratio = area / float(rw * rh)
        ay, ax = oy + ry, ox + rx
        interior = bgr[ay:ay + rh, ax:ax + rw]
        int_luma = float(cv2.cvtColor(interior, cv2.COLOR_BGR2GRAY).mean())
        int_sat = float((interior.max(axis=2).astype(np.float32) - interior.min(axis=2).astype(np.float32)).mean())
        edge_score = 0.0
        sides_ok = 0
        checks = []
        if ay > 0:
            checks.append(("top", bgr[ay, ax:ax + rw], bgr[ay - 1, ax:ax + rw]))
        if ay + rh < H:
            checks.append(("bottom", bgr[ay + rh - 1, ax:ax + rw], bgr[ay + rh, ax:ax + rw]))
        if ax > 0:
            checks.append(("left", bgr[ay:ay + rh, ax], bgr[ay:ay + rh, ax - 1]))
        if ax + rw < W:
            checks.append(("right", bgr[ay:ay + rh, ax + rw - 1], bgr[ay:ay + rh, ax + rw]))
        for _, inside_s, outside_s in checks:
            dl = float((inside_s.astype(np.float32).mean(axis=1) - outside_s.astype(np.float32).mean(axis=1)).mean())
            edge_score += abs(dl)
            if dl > 6.0:
                sides_ok += 1
        avg_edge = edge_score / max(1, len(checks))
        # Accept clean rectangular overlay regions with crisp bright step borders
        # (rejects rounded/organic bright highlights or white clothing with soft/partial edges)
        if fill_ratio >= args.fill_min and (
            (sides_ok >= 3 and avg_edge >= 10.0)
            or (sides_ok >= 2 and fill_ratio >= 0.96 and avg_edge >= 15.0)
            or (fill_ratio >= 0.98 and avg_edge >= 18.0)
        ):
            # Estimate translucent white veil alpha from brighter border vs interior if outside is colored
            est_alpha = None
            out_means = []
            for _, _, outside_s in checks:
                om = outside_s.astype(np.float32).mean(axis=0)
                if (om.max() - om.min()) > 15.0 and om.mean() < 240.0:
                    out_means.append(om)
            if out_means:
                om_avg = np.mean(out_means, axis=0)
                im_avg = interior.astype(np.float32).mean(axis=(0, 1))
                denom = 255.0 - om_avg.min()
                if denom > 20.0:
                    est_alpha = float(np.clip(1.0 - (255.0 - im_avg.min()) / denom, 0.3, 0.98))
            found.append((area, ax, ay, rw, rh, fill_ratio, int_luma, int_sat, avg_edge, est_alpha))

    found.sort(reverse=True)
    print(f"# Detected overlay rects in box=({ox},{oy},{cw},{ch}) image={W}x{H} (luma>={args.luma_min}, sat<={args.sat_max})")
    if not found:
        print("# (none found — try lowering --luma-min or raising --sat-max)")
        return
    rect_str_parts = []
    for area, ax, ay, rw, rh, fill_r, il, isat, edge, ea in found:
        alpha_s = f"{ea:.2f}" if ea is not None else "n/a"
        print(f"  rect x={ax} y={ay} w={rw} h={rh}  area={area}  fill={fill_r:.2f}  luma={il:.1f}  sat={isat:.1f}  edge={edge:.1f}  est_white_alpha={alpha_s}")
        rect_str_parts.append(f"{ax},{ay},{rw},{rh}")
    print(f"# Suggested --mask-rects: {';'.join(rect_str_parts)}")


def cmd_ghost(args):
    """Unmix a translucent white veil or stretch contrast to reveal underlying ghost contours."""
    bgr = cv2.imread(args.input, cv2.IMREAD_COLOR)
    if bgr is None:
        sys.exit(f"Failed to read {args.input}")
    H, W = bgr.shape[:2]
    ox, oy, cw, ch = args.box if args.box else (0, 0, W, H)
    roi = bgr[oy:oy + ch, ox:ox + cw].copy()
    if args.mode == "clahe":
        lab = cv2.cvtColor(roi, cv2.COLOR_BGR2LAB)
        l, a, b = cv2.split(lab)
        clahe = cv2.createCLAHE(clipLimit=args.clip, tileGridSize=(8, 8))
        out = cv2.cvtColor(cv2.merge([clahe.apply(l), a, b]), cv2.COLOR_LAB2BGR)
    else:
        alpha = float(np.clip(args.alpha, 0.05, 0.96))
        f = roi.astype(np.float32)
        unmixed = np.clip((f - 255.0 * alpha) / (1.0 - alpha), 0, 255).astype(np.uint8)
        if args.mask_luma > 0:
            gray = cv2.cvtColor(roi, cv2.COLOR_BGR2GRAY).astype(np.float32)
            sat = roi.max(axis=2).astype(np.float32) - roi.min(axis=2).astype(np.float32)
            m = (gray >= args.mask_luma) & (sat <= args.mask_sat)
            out = roi.copy()
            out[m] = unmixed[m]
        else:
            out = unmixed
    if args.scale != 1:
        nw, nh = max(1, int(round(out.shape[1] * args.scale))), max(1, int(round(out.shape[0] * args.scale)))
        out = cv2.resize(out, (nw, nh), interpolation=cv2.INTER_NEAREST)
    ensure_parent(args.output)
    cv2.imwrite(args.output, out)
    print(f"Saved ghost contour reveal ({args.mode}, alpha={args.alpha:.2f}, box={ox},{oy},{cw},{ch}) -> {args.output}")


def parse_rects(s: str):
    rects = []
    for item in s.split(";"):
        item = item.strip()
        if not item:
            continue
        parts = [int(p.strip()) for p in item.split(",")]
        if len(parts) != 4:
            raise argparse.ArgumentTypeError("each rect in --mask-rects must be X,Y,W,H")
        rects.append(tuple(parts))
    return rects


def bgr_to_hex(bgr) -> str:
    b, g, r = [int(np.clip(round(float(v)), 0, 255)) for v in bgr]
    return f"#{r:02x}{g:02x}{b:02x}"


def estimate_rect_alpha(bgr: np.ndarray, rect) -> float:
    """Estimate translucent white veil alpha from border step of rect (0.0 if opaque/non-veil)."""
    H, W = bgr.shape[:2]
    x, y, w, h = rect
    ins, outs = [], []
    if y >= 2 and y + 1 < H and w > 4:
        ins.append(bgr[y + 1, x + 2:x + w - 2])
        outs.append(bgr[y - 2, x + 2:x + w - 2])
    if y + h + 1 < H and y + h - 2 >= 0 and w > 4:
        ins.append(bgr[y + h - 2, x + 2:x + w - 2])
        outs.append(bgr[y + h + 1, x + 2:x + w - 2])
    if x >= 2 and x + 1 < W and h > 4:
        ins.append(bgr[y + 2:y + h - 2, x + 1])
        outs.append(bgr[y + 2:y + h - 2, x - 2])
    if x + w + 1 < W and x + w - 2 >= 0 and h > 4:
        ins.append(bgr[y + 2:y + h - 2, x + w - 2])
        outs.append(bgr[y + 2:y + h - 2, x + w + 1])
    if not ins:
        return 0.0
    pin = np.concatenate(ins, axis=0).astype(np.float32)
    pout = np.concatenate(outs, axis=0).astype(np.float32)
    # Require outside to have meaningful color depth and inside to be brighter
    valid = ((255.0 - pout) > 25.0) & ((pin - pout) > 8.0)
    if valid.sum() < 20:
        return 0.0
    # If almost all inside pixels are saturated near 255, treat as opaque white box
    if float(np.median(pin[valid])) >= 253.5:
        return 0.0
    a = 1.0 - (255.0 - pin[valid]) / (255.0 - pout[valid])
    a_med = float(np.median(a))
    if a_med < 0.25 or a_med > 0.96:
        return 0.0
    return float(np.clip(a_med, 0.30, 0.94))


def _sample_bilinear(img: np.ndarray, x: float, y: float) -> float:
    H, W = img.shape[:2]
    x = float(np.clip(x, 0.0, W - 1.001))
    y = float(np.clip(y, 0.0, H - 1.001))
    x0, y0 = int(x), int(y)
    dx, dy = x - x0, y - y0
    return (
        img[y0, x0] * (1 - dx) * (1 - dy)
        + img[y0, x0 + 1] * dx * (1 - dy)
        + img[y0 + 1, x0] * (1 - dx) * dy
        + img[y0 + 1, x0 + 1] * dx * dy
    )


def _refine_ridge_point(gray: np.ndarray, x: float, y: float, nx: float, ny: float, half_w: int = 5):
    """Find sub-pixel darkest ridge point along normal (nx, ny) around (x, y).
    Returns (rx, ry, min_val, local_bg, width_px)."""
    offs = np.arange(-half_w, half_w + 1, 0.5, dtype=np.float32)
    vals = np.array([_sample_bilinear(gray, x + nx * o, y + ny * o) for o in offs], dtype=np.float32)
    # Local background from wider offsets
    bg_offs = [-10, -8, -7, 7, 8, 10]
    bg_vals = [_sample_bilinear(gray, x + nx * o, y + ny * o) for o in bg_offs]
    local_bg = float(np.percentile(bg_vals, 75))
    idx = int(np.argmin(vals))
    min_val = float(vals[idx])
    # Sub-pixel weighted centroid within +-2.5px of minimum
    lo = max(0, idx - 5)
    hi = min(len(offs), idx + 6)
    weights = np.maximum(0.0, (local_bg - vals[lo:hi]) - 0.35 * max(0.0, local_bg - min_val))
    if weights.sum() > 1e-4:
        off_sub = float((offs[lo:hi] * weights).sum() / weights.sum())
    else:
        off_sub = float(offs[idx])
    # Measure crisp core ink stroke width (30% threshold avoids inflating width with rim-lit shadow halo)
    thresh = min_val + 0.30 * max(1.0, local_bg - min_val)
    l_idx = idx
    while l_idx > 0 and vals[l_idx - 1] < thresh:
        l_idx -= 1
    r_idx = idx
    while r_idx + 1 < len(vals) and vals[r_idx + 1] < thresh:
        r_idx += 1
    width_px = float((offs[r_idx] - offs[l_idx]) + 0.5)
    return x + nx * off_sub, y + ny * off_sub, min_val, local_bg, width_px


def _track_ridge_2d(gray: np.ndarray, start_xy, init_dir, bounds, is_masked=None,
                    allow_masked=True, allow_unmasked=True, step_px=3.0, max_steps=160,
                    drop_min=22.0, luma_max=175.0, max_turn_deg=35.0):
    """March along a dark 2D ridge with sub-pixel perpendicular refinement."""
    x0, y0, x1, y1 = bounds
    H, W = gray.shape[:2]
    pts = [tuple(start_xy)]
    widths = []
    dx, dy = float(init_dir[0]), float(init_dir[1])
    norm = float(np.hypot(dx, dy))
    if norm < 1e-6:
        return pts, widths
    dx, dy = dx / norm, dy / norm
    cos_max = float(np.cos(np.radians(max_turn_deg)))
    weak_streak = 0

    for _ in range(max_steps):
        px, py = pts[-1]
        gx, gy = px + dx * step_px, py + dy * step_px
        if not (x0 <= gx < x1 and y0 <= gy < y1 and 2 <= gx < W - 2 and 2 <= gy < H - 2):
            break
        if is_masked is not None:
            m = bool(is_masked[int(round(gy)), int(round(gx))])
            if m and not allow_masked:
                break
            if (not m) and not allow_unmasked:
                break
        nx, ny = -dy, dx
        rx, ry, min_val, local_bg, w_px = _refine_ridge_point(gray, gx, gy, nx, ny, half_w=5)
        drop = local_bg - min_val
        # Inside masked ghost regions, luma can be slightly higher; outside, ink is clearly dark
        in_m = bool(is_masked[int(round(ry)), int(round(rx))]) if is_masked is not None else False
        ok = (drop >= (drop_min * (0.75 if in_m else 1.0))) and (min_val <= (luma_max + (35.0 if in_m else 0.0)))
        if not ok:
            weak_streak += 1
            if weak_streak >= 2:
                break
            # Coast 1 step straight to bridge tiny highlight crossings
            rx, ry = gx, gy
        else:
            weak_streak = 0
            if not in_m:
                widths.append(w_px)

        vx, vy = rx - px, ry - py
        vn = float(np.hypot(vx, vy))
        if vn < 0.5:
            break
        ux, uy = vx / vn, vy / vn
        if ux * dx + uy * dy < cos_max:
            break
        # Gently smooth direction estimate to prevent jitter
        dx, dy = 0.55 * dx + 0.45 * ux, 0.55 * dy + 0.45 * uy
        dn = float(np.hypot(dx, dy))
        dx, dy = dx / dn, dy / dn
        pts.append((rx, ry))
    if weak_streak > 0 and len(pts) > weak_streak:
        pts = pts[:-weak_streak]
    return pts, widths


def _smooth_polyline(pts, passes=2):
    """Light Gaussian-like 3-tap smoothing preserving endpoints."""
    arr = np.array(pts, dtype=np.float64)
    if len(arr) < 5:
        return arr
    for _ in range(passes):
        nxt = arr.copy()
        nxt[1:-1] = 0.25 * arr[:-2] + 0.5 * arr[1:-1] + 0.25 * arr[2:]
        arr = nxt
    return arr


def _fit_catmull_rom_svg(pts, px, py, knot_spacing=32.0, max_err=1.1):
    """Convert dense sub-pixel ridge points to a C1-smooth cubic Bezier SVG path string.
    Adaptively inserts knots where max deviation exceeds max_err px."""
    arr = _smooth_polyline(pts, passes=3)
    if len(arr) < 2:
        return "", []
    # Compute cumulative arc length
    seg_len = np.hypot(np.diff(arr[:, 0]), np.diff(arr[:, 1]))
    s = np.concatenate([[0.0], np.cumsum(seg_len)])
    total = float(s[-1])
    if total < 2.0:
        return "", arr.tolist()

    # Initial uniform arc-length knot indices
    n_seg = max(1, int(round(total / knot_spacing)))
    knot_idxs = [0]
    for k in range(1, n_seg):
        target = total * (k / n_seg)
        idx = int(np.argmin(np.abs(s - target)))
        if idx > knot_idxs[-1] and idx < len(arr) - 1:
            knot_idxs.append(idx)
    knot_idxs.append(len(arr) - 1)

    def eval_beziers(idxs):
        K = arr[idxs]
        m = len(K)
        # Catmull-Rom tangents (centripetal/chord-scaled)
        tans = np.zeros_like(K)
        if m == 2:
            tans[0] = K[1] - K[0]
            tans[1] = K[1] - K[0]
        else:
            tans[0] = (K[1] - K[0])
            tans[-1] = (K[-1] - K[-2])
            for i in range(1, m - 1):
                tans[i] = 0.5 * (K[i + 1] - K[i - 1])
        beziers = []
        for i in range(m - 1):
            p0, p3 = K[i], K[i + 1]
            c1 = p0 + tans[i] / 3.0
            c2 = p3 - tans[i + 1] / 3.0
            beziers.append((p0, c1, c2, p3))
        return beziers

    # Adaptive knot refinement up to 6 insertions
    for _ in range(6):
        beziers = eval_beziers(knot_idxs)
        worst_err = 0.0
        worst_idx = -1
        for seg_i, (p0, c1, c2, p3) in enumerate(beziers):
            i0, i1 = knot_idxs[seg_i], knot_idxs[seg_i + 1]
            if i1 - i0 < 4:
                continue
            sub_s = s[i0:i1 + 1]
            denom = max(1e-6, sub_s[-1] - sub_s[0])
            ts = (sub_s - sub_s[0]) / denom
            mt = 1.0 - ts
            eval_pts = (
                (mt ** 3)[:, None] * p0
                + (3 * (mt ** 2) * ts)[:, None] * c1
                + (3 * mt * (ts ** 2))[:, None] * c2
                + (ts ** 3)[:, None] * p3
            )
            errs = np.hypot(eval_pts[:, 0] - arr[i0:i1 + 1, 0], eval_pts[:, 1] - arr[i0:i1 + 1, 1])
            loc = int(np.argmax(errs))
            if float(errs[loc]) > worst_err:
                worst_err = float(errs[loc])
                worst_idx = i0 + loc
        if worst_err <= max_err or worst_idx <= 0 or worst_idx in knot_idxs:
            break
        knot_idxs.append(worst_idx)
        knot_idxs.sort()

    beziers = eval_beziers(knot_idxs)
    p0 = beziers[0][0]
    parts = [f"M {p0[0]-px:.1f},{p0[1]-py:.1f}"]
    sampled = []
    for (a, c1, c2, b) in beziers:
        parts.append(
            f"C {c1[0]-px:.1f},{c1[1]-py:.1f} {c2[0]-px:.1f},{c2[1]-py:.1f} {b[0]-px:.1f},{b[1]-py:.1f}"
        )
        ts = np.linspace(0.0, 1.0, 16)
        mt = 1.0 - ts
        ep = (
            (mt ** 3)[:, None] * a
            + (3 * (mt ** 2) * ts)[:, None] * c1
            + (3 * mt * (ts ** 2))[:, None] * c2
            + (ts ** 3)[:, None] * b
        )
        sampled.extend(ep.tolist())
    return " ".join(parts), sampled


def _sample_side_color(bgr: np.ndarray, gray: np.ndarray, x: float, y: float, nx: float, ny: float, is_masked=None):
    """Sample median non-ink BGR color 7..12px along (nx, ny) from (x, y) in undamaged pixels."""
    H, W = bgr.shape[:2]
    cols = []
    for d in (7, 9, 11, 13):
        sx, sy = int(round(x + nx * d)), int(round(y + ny * d))
        if 0 <= sx < W and 0 <= sy < H:
            if is_masked is not None and is_masked[sy, sx]:
                continue
            if gray[sy, sx] > 95:
                cols.append(bgr[sy, sx])
    if not cols:
        return None
    return np.median(np.array(cols, dtype=np.float32), axis=0)


def cmd_trace(args):
    """Extract border crossings with tangents/widths/side-colors, spatial 4-border color profile,
    smooth C1 cubic Bezier ghost-contour paths, and tangent-matched Hermite bridges."""
    bgr = cv2.imread(args.input, cv2.IMREAD_COLOR)
    if bgr is None:
        sys.exit(f"Failed to read {args.input}")
    H, W = bgr.shape[:2]
    mask_rects = parse_rects(args.mask_rects) if args.mask_rects else []
    if not args.box and not mask_rects:
        sys.exit("trace requires --box X,Y,W,H and/or --mask-rects")

    # If --mask-rects is given and --box strictly encloses one or more mask rects (e.g. caller passed
    # the padded patch canvas as --box), treat ONLY --mask-rects as the defect regions and trace the
    # largest defect rect (using --box origin as fallback --patch-origin).
    box_encloses_masks = False
    if args.box and mask_rects:
        bx, by, bw, bh = args.box
        for (rx, ry, rw, rh) in mask_rects:
            if bx <= rx and by <= ry and bx + bw >= rx + rw and by + bh >= ry + rh and (bw * bh) > (rw * rh) * 1.15:
                box_encloses_masks = True
                break

    if mask_rects and (not args.box or box_encloses_masks):
        all_rects = list(mask_rects)
        ox, oy, cw, ch = max(all_rects, key=lambda r: r[2] * r[3])
        if args.patch_origin:
            px, py = (int(v) for v in args.patch_origin.split(","))
        elif args.box:
            px, py = args.box[0], args.box[1]
        else:
            px, py = ox, oy
    else:
        ox, oy, cw, ch = args.box
        px, py = (int(v) for v in args.patch_origin.split(",")) if args.patch_origin else (ox, oy)
        all_rects = list(mask_rects) if mask_rects else [(ox, oy, cw, ch)]
        if (ox, oy, cw, ch) not in all_rects:
            all_rects.insert(0, (ox, oy, cw, ch))

    # Build expanded working image: undamaged outside rects, unmixed inside each rect
    is_masked = np.zeros((H, W), dtype=bool)
    work_bgr = bgr.copy()
    alpha_report = []
    for rect in all_rects:
        rx, ry, rw, rh = rect
        rx0, ry0 = max(0, rx), max(0, ry)
        rx1, ry1 = min(W, rx + rw), min(H, ry + rh)
        is_masked[ry0:ry1, rx0:rx1] = True
        if str(args.alpha).lower() == "auto":
            a = estimate_rect_alpha(bgr, (rx0, ry0, rx1 - rx0, ry1 - ry0))
        else:
            a = float(args.alpha)
        alpha_report.append((rect, a))
        if a > 0.0:
            sub = bgr[ry0:ry1, rx0:rx1].astype(np.float32)
            unm = np.clip((sub - 255.0 * a) / (1.0 - a), 0, 255).astype(np.uint8)
            work_bgr[ry0:ry1, rx0:rx1] = unm

    full_g = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY).astype(np.float32)
    full_sat = bgr.max(axis=2).astype(np.float32) - bgr.min(axis=2).astype(np.float32)
    work_g = cv2.cvtColor(work_bgr, cv2.COLOR_BGR2GRAY).astype(np.float32)
    work_gs = cv2.GaussianBlur(work_g, (3, 3), 0.6)

    margin = max(8, int(args.margin))
    # Expanded search bounds covering union of all_rects + margin
    ux0 = max(2, min(r[0] for r in all_rects) - margin)
    uy0 = max(2, min(r[1] for r in all_rects) - margin)
    ux1 = min(W - 2, max(r[0] + r[2] for r in all_rects) + margin)
    uy1 = min(H - 2, max(r[1] + r[3] for r in all_rects) + margin)

    # 1. Detect ALL 4 border crossings + measure inward tangent, stroke width, ink hex, & side colors
    alpha_desc = ", ".join(f"({r[0]},{r[1]},{r[2]},{r[3]}):a={a:.2f}" for r, a in alpha_report)
    print(f"# Trace analysis for box=({ox},{oy},{cw},{ch}) patch_origin=({px},{py}) margin={margin}px [{alpha_desc}]")
    print("# 1. Border crossings (exact crossing, inward tangent into box, true width, ink hex, left/right side colors):")

    crossings = []  # dicts with side, x, y, tx, ty, width, ink_hex, col_L, col_R, out_pts

    def analyze_side(side_name, strip_len, sample_xy_fn, out_norm):
        vals_luma = np.zeros(strip_len, dtype=np.float32)
        vals_sat = np.zeros(strip_len, dtype=np.float32)
        for i in range(strip_len):
            sx, sy = sample_xy_fn(i, 2)
            vals_luma[i] = full_g[sy, sx]
            vals_sat[i] = full_sat[sy, sx]
        ink = np.where(vals_luma < 115)[0]
        runs = []
        for v in ink:
            if not runs or v > runs[-1][1] + 2:
                runs.append([int(v), int(v)])
            else:
                runs[-1][1] = int(v)
        # Keep only genuine dark ink runs (min luma < 85) to reject soft midtone shadows
        runs = [r for r in runs if float(vals_luma[r[0]:r[1] + 1].min()) < 85.0]
        cool = np.where((vals_luma >= 140) & (vals_sat < 22))[0]
        c_runs = []
        for v in cool:
            if not c_runs or v > c_runs[-1][1] + 3:
                c_runs.append([int(v), int(v)])
            else:
                c_runs[-1][1] = int(v)

        if not runs:
            print(f"  {side_name:6s} ink: none")
        for a_i, b_i in runs:
            mid = (a_i + b_i) // 2
            cx, cy = sample_xy_fn(mid, 2)
            # Find best outward ridge direction in undamaged pixels on a 5px semicircle
            onx, ony = out_norm
            best_dir = (onx, ony)
            best_score = 1e9
            for ang_deg in range(-78, 81, 6):
                rad = np.radians(ang_deg)
                ca, sa = np.cos(rad), np.sin(rad)
                cand_dx = onx * ca - ony * sa
                cand_dy = onx * sa + ony * ca
                # Average luma along r=4,7,10 in undamaged art
                sc_vals = []
                ok_ray = True
                for r in (4.0, 7.0, 10.0):
                    rx, ry = cx + cand_dx * r, cy + cand_dy * r
                    if not (2 <= rx < W - 2 and 2 <= ry < H - 2) or is_masked[int(round(ry)), int(round(rx))]:
                        ok_ray = False
                        break
                    sc_vals.append(_sample_bilinear(full_g, rx, ry))
                if ok_ray and sc_vals:
                    sc = float(np.mean(sc_vals))
                    if sc < best_score:
                        best_score = sc
                        best_dir = (cand_dx, cand_dy)

            # Track outward in undamaged pixels (also allowing crossing other boxes if connected)
            out_pts, out_widths = _track_ridge_2d(
                work_gs, (float(cx), float(cy)), best_dir, (ux0, uy0, ux1, uy1),
                is_masked=is_masked, allow_masked=False, allow_unmasked=True,
                step_px=3.0, max_steps=max(10, margin // 2), drop_min=20.0, luma_max=155.0,
            )
            # Compute inward tangent from first ~18px of outward tracked path
            if len(out_pts) >= 3:
                k_end = min(len(out_pts) - 1, 6)
                vx = out_pts[0][0] - out_pts[k_end][0]
                vy = out_pts[0][1] - out_pts[k_end][1]
                vn = float(np.hypot(vx, vy))
                tx, ty = (vx / vn, vy / vn) if vn > 1e-4 else (-onx, -ony)
            else:
                tx, ty = -best_dir[0], -best_dir[1]
            # Snap exact crossing onto the box border edge (2px inward from d=2 sample)
            bx = float(cx) - onx * 2.0
            by = float(cy) - ony * 2.0
            # True stroke width (prefer away-from-border outward samples to avoid edge clipping) & darkest ink hex
            mid_widths = out_widths[1:] if len(out_widths) >= 3 else out_widths
            true_w = float(np.median(mid_widths)) if mid_widths else float(min(b_i - a_i + 1, 4))
            patch_sub = bgr[max(0, cy - 2):min(H, cy + 3), max(0, cx - 2):min(W, cx + 3)]
            sub_g = cv2.cvtColor(patch_sub, cv2.COLOR_BGR2GRAY)
            mi = np.unravel_index(int(np.argmin(sub_g)), sub_g.shape)
            ink_hex = bgr_to_hex(patch_sub[mi])
            # Side colors relative to inward tangent (left normal = (-ty, tx), right normal = (ty, -tx))
            # Step further out along out_pts if near-border sample lands inside masked box (shallow crossing)
            col_L, col_R = None, None
            probe_idxs = [min(k, len(out_pts) - 1) for k in (2, 4, 7, 10)]
            for k in probe_idxs:
                sp = out_pts[k]
                if col_L is None:
                    col_L = _sample_side_color(bgr, full_g, sp[0], sp[1], -ty, tx, is_masked)
                if col_R is None:
                    col_R = _sample_side_color(bgr, full_g, sp[0], sp[1], ty, -tx, is_masked)
                if col_L is not None and col_R is not None:
                    break
            cL_s = bgr_to_hex(col_L) if col_L is not None else "n/a"
            cR_s = bgr_to_hex(col_R) if col_R is not None else "n/a"
            ang_in = float(np.degrees(np.arctan2(ty, tx)))

            cid = len(crossings)
            crossings.append({
                "id": cid, "side": side_name, "x": bx, "y": by, "sx": float(cx), "sy": float(cy),
                "tx": tx, "ty": ty, "width": true_w, "ink_hex": ink_hex,
                "col_L": col_L, "col_R": col_R, "out_pts": out_pts, "out_norm": out_norm,
            })
            print(
                f"  [C{cid}] {side_name:6s} abs=({bx:6.1f},{by:6.1f}) local=({bx-px:5.1f},{by-py:5.1f}) "
                f"inward_tan=({tx:+.2f},{ty:+.2f})[{ang_in:+6.1f}deg] w={true_w:.1f}px ink={ink_hex} "
                f"sideL={cL_s} sideR={cR_s}"
            )

        if c_runs:
            def fmt_coord(i):
                sx, sy = sample_xy_fn(i, 0)
                return f"x={sx}(lx={sx-px})" if side_name in ("top", "bottom") else f"y={sy}(ly={sy-py})"
            cool_s = ", ".join(f"{fmt_coord(a)}..{fmt_coord(b)}" for a, b in c_runs if (b - a + 1) >= 6)
            if cool_s:
                print(f"  {side_name:6s} white/gray_region: {cool_s}")

    if oy >= 2:
        analyze_side("top", cw, lambda i, d: (ox + i, oy - d), (0.0, -1.0))
    if oy + ch + 1 < H:
        analyze_side("bottom", cw, lambda i, d: (ox + i, oy + ch - 1 + d), (0.0, 1.0))
    if ox >= 2:
        analyze_side("left", ch, lambda i, d: (ox - d, oy + i), (-1.0, 0.0))
    if ox + cw + 1 < W:
        analyze_side("right", ch, lambda i, d: (ox + cw - 1 + d, oy + i), (1.0, 0.0))

    # 2. Spatial 4-border color profile (sampled 3px outside each edge via 3x3 median)
    print("# 2. Spatial 4-border undamaged color profile (3px outside box, local coords):")
    def print_border_profile(side_name, length, xy_fn, n_samples=9):
        idxs = np.linspace(0, max(0, length - 1), min(n_samples, max(2, length // 12 + 1))).astype(int)
        items = []
        for i in idxs:
            sx, sy = xy_fn(int(i))
            if not (1 <= sx < W - 1 and 1 <= sy < H - 1):
                continue
            med = np.median(bgr[sy - 1:sy + 2, sx - 1:sx + 2].reshape(-1, 3), axis=0)
            gl = float(0.114 * med[0] + 0.587 * med[1] + 0.299 * med[2])
            # If sample landed right on dark ink, nudge slightly along border to show nearest surface hex
            tag = ""
            if gl < 110:
                nudged = None
                for off in (4, -4, 7, -7):
                    ni = int(np.clip(int(i) + off, 0, length - 1))
                    nsx, nsy = xy_fn(ni)
                    if 1 <= nsx < W - 1 and 1 <= nsy < H - 1:
                        nm = np.median(bgr[nsy - 1:nsy + 2, nsx - 1:nsx + 2].reshape(-1, 3), axis=0)
                        ngl = float(0.114 * nm[0] + 0.587 * nm[1] + 0.299 * nm[2])
                        if ngl >= 115:
                            nudged = (nsx, nsy, nm)
                            break
                if nudged is not None:
                    sx, sy, med = nudged
                else:
                    tag = "[INK]"
            coord = f"lx={sx-px}" if side_name in ("top", "bottom") else f"ly={sy-py}"
            items.append(f"{coord}:{bgr_to_hex(med)}{tag}")
        print(f"  {side_name:6s}: " + "  ".join(items))

    if oy >= 4:
        print_border_profile("top", cw, lambda i: (ox + i, oy - 3))
    if oy + ch + 3 < H:
        print_border_profile("bottom", cw, lambda i: (ox + i, oy + ch + 2))
    if ox >= 4:
        print_border_profile("left", ch, lambda i: (ox - 3, oy + i))
    if ox + cw + 3 < W:
        print_border_profile("right", ch, lambda i: (ox + cw + 2, oy + i))

    # Flag strong tonal/material splits across border crossings (signals separate closed SVG regions)
    for c in crossings:
        if c["col_L"] is not None and c["col_R"] is not None:
            cd = float(np.linalg.norm(c["col_L"] - c["col_R"]))
            if cd >= 28.0:
                print(
                    f"  [SPLIT at C{c['id']}] sideL={bgr_to_hex(c['col_L'])} vs sideR={bgr_to_hex(c['col_R'])} "
                    f"(delta={cd:.0f}) -> shade these two sides as SEPARATE closed regions!"
                )

    # Secondary defect rects summary (when --mask-rects has multiple boxes)
    sec_rects = [r for r in all_rects if r != (ox, oy, cw, ch)]
    if sec_rects:
        print("# 2b. Secondary defect rect undamaged border medians (local coords):")
        for (srx, sry, srw, srh) in sec_rects:
            parts = []
            for sn, slen, sfn in [
                ("top", srw, lambda i, rx=srx, ry=sry: (rx + i, ry - 3)),
                ("bottom", srw, lambda i, rx=srx, ry=sry, rh=srh: (rx + i, ry + rh + 2)),
                ("left", srh, lambda i, rx=srx, ry=sry: (rx - 3, ry + i)),
                ("right", srh, lambda i, rx=srx, ry=sry, rw=srw: (rx + rw + 2, ry + i)),
            ]:
                cols = []
                ink_pos = []
                for i in range(slen):
                    sx, sy = sfn(i)
                    if 0 <= sx < W and 0 <= sy < H:
                        gl = full_g[sy, sx]
                        if gl < 90:
                            ink_pos.append(sx - px if sn in ("top", "bottom") else sy - py)
                        elif gl <= 248:
                            cols.append(bgr[sy, sx])
                hcol = bgr_to_hex(np.median(cols, axis=0)) if cols else "n/a"
                ink_s = f"(ink@{int(round(np.median(ink_pos)))})" if ink_pos else ""
                parts.append(f"{sn}={hcol}{ink_s}")
            print(f"  rect=({srx},{sry},{srw},{srh}) local=({srx-px},{sry-py}): " + "  ".join(parts))

    # 3. Trace continuous contours through ghost/masked interiors starting from each border crossing
    traced_curves = []
    matched_cids = set()

    for c in crossings:
        if c["id"] in matched_cids:
            continue
        # Only trace inward if inward tangent actually enters the box
        onx, ony = c["out_norm"]
        if c["tx"] * (-onx) + c["ty"] * (-ony) < 0.05:
            continue
        in_pts, _ = _track_ridge_2d(
            work_gs, (c["x"], c["y"]), (c["tx"], c["ty"]), (ux0, uy0, ux1, uy1),
            is_masked=is_masked, allow_masked=True, allow_unmasked=True,
            step_px=3.0, max_steps=200, drop_min=max(16.0, args.drop_min * 0.75), luma_max=185.0,
        )
        # Count how many points actually went inside the primary box
        n_inside = sum(1 for (x, y) in in_pts if ox <= x < ox + cw and oy <= y < oy + ch)
        if n_inside < 5:
            continue

        # Also trace outward from c["id"] allowing crossing secondary boxes (e.g. multi-rect cluster!)
        ext_out_pts, ext_widths = _track_ridge_2d(
            work_gs, (c["sx"], c["sy"]), (-c["tx"], -c["ty"]), (ux0, uy0, ux1, uy1),
            is_masked=is_masked, allow_masked=True, allow_unmasked=True,
            step_px=3.0, max_steps=120, drop_min=max(16.0, args.drop_min * 0.75), luma_max=185.0,
        )
        full_chain = list(reversed(ext_out_pts[1:])) + in_pts

        # Check if this chain passed close to (or ended pointing toward) another border crossing c2
        partner_id = None
        end_pt = in_pts[-1]
        if len(in_pts) >= 3:
            evx, evy = end_pt[0] - in_pts[-3][0], end_pt[1] - in_pts[-3][1]
            evn = float(np.hypot(evx, evy))
            edx, edy = (evx / evn, evy / evn) if evn > 1e-4 else (0.0, 0.0)
        else:
            edx, edy = c["tx"], c["ty"]

        best_partner = None
        best_pdist = 1e9
        for c2 in crossings:
            if c2["id"] == c["id"] or c2["id"] in matched_cids:
                continue
            dists = [np.hypot(pt[0] - c2["x"], pt[1] - c2["y"]) for pt in in_pts[3:]]
            d_min = min(dists) if dists else 1e9
            d_end = float(np.hypot(end_pt[0] - c2["x"], end_pt[1] - c2["y"]))
            # Either passed within 10px, or ended within 24px heading toward c2 (opposite c2's inward tangent)
            aligned = (edx * (-c2["tx"]) + edy * (-c2["ty"])) > 0.45
            if d_min <= 10.0 or (d_end <= 24.0 and aligned):
                if d_end < best_pdist:
                    best_pdist = d_end
                    best_partner = (c2, d_min <= 10.0)

        if best_partner is not None:
            c2, already_reached = best_partner
            partner_id = c2["id"]
            matched_cids.add(c2["id"])
            # Extend smoothly through c2 and out into undamaged art along c2's outward contour!
            # Check if in_pts didn't already march far past c2 into undamaged margin
            if float(np.hypot(in_pts[-1][0] - c2["x"], in_pts[-1][1] - c2["y"])) < 18.0:
                if float(np.hypot(full_chain[-1][0] - c2["x"], full_chain[-1][1] - c2["y"])) > 2.0:
                    full_chain.append((c2["x"], c2["y"]))
                ext2_pts, ext2_w = _track_ridge_2d(
                    work_gs, (c2["sx"], c2["sy"]), (-c2["tx"], -c2["ty"]), (ux0, uy0, ux1, uy1),
                    is_masked=is_masked, allow_masked=True, allow_unmasked=True,
                    step_px=3.0, max_steps=120, drop_min=max(16.0, args.drop_min * 0.75), luma_max=185.0,
                )
                full_chain.extend(ext2_pts)
                ext_widths.extend(ext2_w)
        matched_cids.add(c["id"])

        all_w = ([c["width"]] + ext_widths) if ext_widths else [c["width"]]
        med_w = float(np.median(all_w))
        svg_d, sampled = _fit_catmull_rom_svg(full_chain, px, py, knot_spacing=32.0, max_err=1.1)
        traced_curves.append({
            "kind": "traced",
            "from_cid": c["id"],
            "to_cid": partner_id,
            "pts": full_chain,
            "sampled": sampled,
            "svg_d": svg_d,
            "width": med_w,
            "ink_hex": c["ink_hex"],
        })

    # Fallback: if no crossing-seeded trace succeeded (e.g. internal contour not hitting border),
    # run column scan strictly inside interior (inset 4px to ignore box border artifacts)
    if not traced_curves and ch > 10 and cw > 10:
        inset = 4
        roi_g = work_gs[oy + inset:oy + ch - inset, ox + inset:ox + cw - inset]
        col_pts = []
        for x in range(0, roi_g.shape[1], max(1, args.step)):
            col = roi_g[:, x]
            med = float(np.median(col))
            idx = int(np.argmin(col))
            val = float(col[idx])
            if med - val >= args.drop_min and val < 175.0:
                col_pts.append((float(ox + inset + x), float(oy + inset + idx)))
        chain = []
        for pt in col_pts:
            if not chain or abs(pt[1] - chain[-1][1]) <= args.max_jump:
                chain.append(pt)
            elif len(chain) < 4:
                chain = [pt]
        if len(chain) >= 2:
            svg_d, sampled = _fit_catmull_rom_svg(chain, px, py, knot_spacing=32.0, max_err=1.1)
            traced_curves.append({
                "kind": "traced",
                "from_cid": None,
                "to_cid": None,
                "pts": chain,
                "sampled": sampled,
                "svg_d": svg_d,
                "width": 2.4,
                "ink_hex": "#190e12",
            })

    # 4. Tangent-matched Hermite cubic Bezier bridges for unmatched (occluded) crossing pairs
    unmatched = [c for c in crossings if c["id"] not in matched_cids]
    used_bridge = set()
    bridges = []
    # Score compatible pairs by side-color match & inward tangent compatibility
    cand_pairs = []
    for i in range(len(unmatched)):
        for j in range(i + 1, len(unmatched)):
            a, b = unmatched[i], unmatched[j]
            if a["side"] == b["side"]:
                continue
            dist = float(np.hypot(b["x"] - a["x"], b["y"] - a["y"]))
            if dist < 12.0:
                continue
            # Check inward tangents actually enter the box and progress toward each other (no 180-deg loops!)
            a_in = a["tx"] * (-a["out_norm"][0]) + a["ty"] * (-a["out_norm"][1])
            b_in = b["tx"] * (-b["out_norm"][0]) + b["ty"] * (-b["out_norm"][1])
            if a_in < -0.15 or b_in < -0.15:
                continue
            ux_ab, uy_ab = (b["x"] - a["x"]) / dist, (b["y"] - a["y"]) / dist
            dot_a = a["tx"] * ux_ab + a["ty"] * uy_ab
            dot_b = b["tx"] * (-ux_ab) + b["ty"] * (-uy_ab)
            if dot_a < -0.15 or dot_b < -0.15:
                continue
            # Check side-color compatibility: since both tangents point INTO the box from opposite ends,
            # left-of-A should match right-of-B and right-of-A should match left-of-B
            color_cost = 0.0
            n_col = 0
            if a["col_L"] is not None and b["col_R"] is not None:
                color_cost += float(np.linalg.norm(a["col_L"] - b["col_R"]))
                n_col += 1
            if a["col_R"] is not None and b["col_L"] is not None:
                color_cost += float(np.linalg.norm(a["col_R"] - b["col_L"]))
                n_col += 1
            avg_col_cost = (color_cost / n_col) if n_col else 45.0
            # Combined geometric + color score (favors smooth tangent alignment & matching materials)
            geom_cost = 25.0 * ((1.0 - dot_a) + (1.0 - dot_b))
            if avg_col_cost <= 95.0:
                cand_pairs.append((avg_col_cost + geom_cost, avg_col_cost, a, b, dist))

    cand_pairs.sort(key=lambda t: t[0])
    for total_score, cost, a, b, dist in cand_pairs:
        if a["id"] in used_bridge or b["id"] in used_bridge:
            continue
        used_bridge.add(a["id"])
        used_bridge.add(b["id"])
        # Smooth Hermite handle length (0.35 * chord), softly clamped near the defect box so curves don't blow out
        h_len = 0.35 * dist
        atx, aty = a["tx"], a["ty"]
        btx, bty = b["tx"], b["ty"]
        c1x = float(np.clip(a["x"] + h_len * atx, ox - 12, ox + cw + 12))
        c1y = float(np.clip(a["y"] + h_len * aty, oy - 12, oy + ch + 12))
        c2x = float(np.clip(b["x"] + h_len * btx, ox - 12, ox + cw + 12))
        c2y = float(np.clip(b["y"] + h_len * bty, oy - 12, oy + ch + 12))
        # Extend endpoints 8px outward along undamaged ink for clean feathered overshoot
        ax_ext, ay_ext = a["x"] - 8.0 * atx, a["y"] - 8.0 * aty
        bx_ext, by_ext = b["x"] - 8.0 * btx, b["y"] - 8.0 * bty
        svg_d = (
            f"M {ax_ext-px:.1f},{ay_ext-py:.1f} L {a['x']-px:.1f},{a['y']-py:.1f} "
            f"C {c1x-px:.1f},{c1y-py:.1f} {c2x-px:.1f},{c2y-py:.1f} {b['x']-px:.1f},{b['y']-py:.1f} "
            f"L {bx_ext-px:.1f},{by_ext-py:.1f}"
        )
        ts = np.linspace(0.0, 1.0, 32)
        mt = 1.0 - ts
        p0 = np.array([a["x"], a["y"]])
        p1 = np.array([c1x, c1y])
        p2 = np.array([c2x, c2y])
        p3 = np.array([b["x"], b["y"]])
        sampled = (
            (mt ** 3)[:, None] * p0
            + (3 * (mt ** 2) * ts)[:, None] * p1
            + (3 * mt * (ts ** 2))[:, None] * p2
            + (ts ** 3)[:, None] * p3
        ).tolist()
        # Avoid under-measuring stroke width when one crossing grazes the border edge obliquely
        a_grazing = abs(a["tx"] * a["out_norm"][0] + a["ty"] * a["out_norm"][1]) < 0.45
        b_grazing = abs(b["tx"] * b["out_norm"][0] + b["ty"] * b["out_norm"][1]) < 0.45
        if a_grazing or b_grazing:
            all_ws = [c["width"] for c in crossings if c["width"] >= 2.0]
            br_w = max(a["width"], b["width"])
            if br_w < 2.2 and all_ws:
                br_w = float(np.clip(np.median(all_ws), 2.0, 3.2))
        else:
            br_w = 0.5 * (a["width"] + b["width"])
        bridges.append({
            "kind": "hermite_bridge",
            "from_cid": a["id"],
            "to_cid": b["id"],
            "col_cost": cost,
            "sampled": sampled,
            "svg_d": svg_d,
            "width": br_w,
            "ink_hex": a["ink_hex"],
            "sideL_hex": bgr_to_hex(a["col_L"]) if a["col_L"] is not None else "n/a",
            "sideR_hex": bgr_to_hex(a["col_R"]) if a["col_R"] is not None else "n/a",
        })

    # 2a. Automatic 2D gradient vector hint for colored surface(s), split across the
    # primary dividing contour when one crosses the defect box so opposite lit/shadow planes
    # never pollute the main region's linearGradient direction.
    surf_pts = []
    for sn, slen, sfn in [
        ("top", cw, lambda i: (ox + i, oy - 3)),
        ("bottom", cw, lambda i: (ox + i, oy + ch + 2)),
        ("left", ch, lambda i: (ox - 3, oy + i)),
        ("right", ch, lambda i: (ox + cw + 2, oy + i)),
    ]:
        for i in range(0, slen, max(4, slen // 24)):
            sx, sy = sfn(i)
            if not (1 <= sx < W - 1 and 1 <= sy < H - 1):
                continue
            med = np.median(bgr[sy - 1:sy + 2, sx - 1:sx + 2].reshape(-1, 3), axis=0)
            gl = float(0.114 * med[0] + 0.587 * med[1] + 0.299 * med[2])
            sat_v = float(med.max() - med.min())
            if 105.0 <= gl <= 246.0 and sat_v >= 22.0:
                surf_pts.append((float(sx), float(sy), gl, med))

    def _emit_shading_vec(label, pts, note):
        if len(pts) < 4:
            return
        pts = sorted(pts, key=lambda t: t[2])
        dark_p = pts[max(0, len(pts) // 10)]
        mid_p = pts[len(pts) // 2]
        light_p = pts[min(len(pts) - 1, (len(pts) * 9) // 10)]
        if (light_p[2] - dark_p[2]) >= 12.0 or "OTHER SIDE" in label:
            lx, ly = int(round(light_p[0] - px)), int(round(light_p[1] - py))
            mx, my = int(round(mid_p[0] - px)), int(round(mid_p[1] - py))
            dx_, dy_ = int(round(dark_p[0] - px)), int(round(dark_p[1] - py))
            print(
                f"  [{label}] lightest@({lx},{ly}):{bgr_to_hex(light_p[3])} "
                f"-> mid@({mx},{my}):{bgr_to_hex(mid_p[3])} "
                f"-> darkest@({dx_},{dy_}):{bgr_to_hex(dark_p[3])} ({note})"
            )

    def _point_side_of_polyline(qx, qy, poly):
        best_d2 = 1e18
        best_sign = 1.0
        for k in range(len(poly) - 1):
            ax, ay = poly[k]
            bx, by = poly[k + 1]
            vx, vy = bx - ax, by - ay
            l2 = vx * vx + vy * vy
            if l2 < 1e-6:
                continue
            t = max(0.0, min(1.0, ((qx - ax) * vx + (qy - ay) * vy) / l2))
            cx_, cy_ = ax + t * vx, ay + t * vy
            d2 = (qx - cx_) ** 2 + (qy - cy_) ** 2
            if d2 < best_d2:
                best_d2 = d2
                cross = vx * (qy - ay) - vy * (qx - ax)
                best_sign = 1.0 if cross >= 0.0 else -1.0
        return best_sign, best_d2

    div_curve = next((tc for tc in traced_curves if len(tc["sampled"]) >= 4 and tc["from_cid"] is not None and tc["to_cid"] is not None), None)
    if div_curve is not None and len(surf_pts) >= 8:
        poly = div_curve["sampled"]
        pos_pts, neg_pts = [], []
        for pt in surf_pts:
            sgn, d2 = _point_side_of_polyline(pt[0], pt[1], poly)
            # Ignore points sitting right on top of the dividing ink contour itself
            if d2 < 9.0:
                continue
            (pos_pts if sgn >= 0 else neg_pts).append(pt)
        if len(pos_pts) >= 4 and len(neg_pts) >= 4:
            main_pts, other_pts = (pos_pts, neg_pts) if len(pos_pts) >= len(neg_pts) else (neg_pts, pos_pts)
            _emit_shading_vec("SHADING VECTOR", main_pts, "main side: align main linearGradient x1,y1->x2,y2 along this direction!")
            _emit_shading_vec("SHADING VECTOR OTHER SIDE", other_pts, "opposite side of traced_1: shade as separate closed region!")
        else:
            _emit_shading_vec("SHADING VECTOR", surf_pts, "align main linearGradient x1,y1->x2,y2 along this direction!")
    elif len(surf_pts) >= 6:
        _emit_shading_vec("SHADING VECTOR", surf_pts, "align main linearGradient x1,y1->x2,y2 along this direction!")

    print(f"# 3. Smooth C1 cubic Bezier SVG paths (local coords for patch_origin={px},{py}, 1x base px):")
    for idx, tc in enumerate(traced_curves, 1):
        ends = f"C{tc['from_cid']}->C{tc['to_cid']}" if tc["from_cid"] is not None else "scan"
        print(f"  <!-- traced_{idx} ({ends}, {len(tc['pts'])} sub-px samples, measured_w={tc['width']:.1f}px) -->")
        print(f'  <path id="traced_{idx}" d="{tc["svg_d"]}" fill="none" stroke="{tc["ink_hex"]}" stroke-width="{tc["width"]:.1f}" stroke-linecap="round"/>')
    for idx, br in enumerate(bridges, 1):
        print(f"  <!-- bridge_{idx} (occluded Hermite C{br['from_cid']}<->C{br['to_cid']}, color_match={br['col_cost']:.1f}, left={br['sideL_hex']} right={br['sideR_hex']}) -->")
        print(f'  <path id="bridge_{idx}" d="{br["svg_d"]}" fill="none" stroke="{br["ink_hex"]}" stroke-width="{br["width"]:.1f}" stroke-linecap="round"/>')

    # 4. Border specular/highlight crossings (thin bright ribbons entering/exiting undamaged border)
    print("# 4. Border specular/highlight crossings (thin bright ribbons on undamaged border, local coords):")
    def print_border_highlights(side_name, length, xy_fn):
        if length < 8:
            return
        lumas = np.array([full_g[xy_fn(i)[1], xy_fn(i)[0]] for i in range(length)], dtype=np.float32)
        hi = np.where(lumas >= 242.0)[0]
        runs = []
        for v in hi:
            if not runs or v > runs[-1][1] + 2:
                runs.append([int(v), int(v)])
            else:
                runs[-1][1] = int(v)
        # Keep narrow local bright peaks (width <= 22px) flanked on BOTH sides by darker surface (drop >= 9)
        kept = []
        for a_i, b_i in runs:
            w_run = b_i - a_i + 1
            if w_run > 22:
                continue
            li = max(0, a_i - 7)
            ri = min(length - 1, b_i + 7)
            l_ref = float(np.median(lumas[max(0, li - 2):max(1, a_i - 2)])) if a_i >= 3 else float(lumas[0])
            r_ref = float(np.median(lumas[min(length - 1, b_i + 3):min(length, ri + 3)])) if b_i + 3 < length else float(lumas[-1])
            peak = float(lumas[a_i:b_i + 1].max())
            if (peak - l_ref) >= 9.0 and (peak - r_ref) >= 9.0:
                sa_x, sa_y = xy_fn(a_i)
                sb_x, sb_y = xy_fn(b_i)
                if side_name in ("top", "bottom"):
                    kept.append(f"lx={sa_x-px}..{sb_x-px}(w={w_run}px)")
                else:
                    kept.append(f"ly={sa_y-py}..{sb_y-py}(w={w_run}px)")
        print(f"  {side_name:6s}: " + (", ".join(kept) if kept else "none"))

    if oy >= 4:
        print_border_highlights("top", cw, lambda i: (ox + i, oy - 3))
    if oy + ch + 3 < H:
        print_border_highlights("bottom", cw, lambda i: (ox + i, oy + ch + 2))
    if ox >= 4:
        print_border_highlights("left", ch, lambda i: (ox - 3, oy + i))
    if ox + cw + 3 < W:
        print_border_highlights("right", ch, lambda i: (ox + cw + 2, oy + i))

    if args.out_overlay:
        vis = work_bgr[uy0:uy1, ux0:ux1].copy()
        sc = 2
        vis = cv2.resize(vis, (vis.shape[1] * sc, vis.shape[0] * sc), interpolation=cv2.INTER_NEAREST)
        # Draw defect box outlines in magenta
        for (rx, ry, rw, rh) in all_rects:
            cv2.rectangle(
                vis,
                ((rx - ux0) * sc, (ry - uy0) * sc),
                ((rx + rw - ux0) * sc, (ry + rh - uy0) * sc),
                (255, 0, 255), 1,
            )
        # Draw traced smooth Beziers in green
        for tc in traced_curves:
            if len(tc["sampled"]) >= 2:
                poly = np.array([[int(round((pt[0] - ux0) * sc)), int(round((pt[1] - uy0) * sc))] for pt in tc["sampled"]], np.int32)
                cv2.polylines(vis, [poly], False, (0, 255, 0), 2, cv2.LINE_AA)
        # Draw Hermite bridges in cyan
        for br in bridges:
            if len(br["sampled"]) >= 2:
                poly = np.array([[int(round((pt[0] - ux0) * sc)), int(round((pt[1] - uy0) * sc))] for pt in br["sampled"]], np.int32)
                cv2.polylines(vis, [poly], False, (255, 255, 0), 2, cv2.LINE_AA)
        # Draw border crossings + inward tangent arrows in yellow/red
        for c in crossings:
            p0 = (int(round((c["x"] - ux0) * sc)), int(round((c["y"] - uy0) * sc)))
            p1 = (int(round((c["x"] + c["tx"] * 18 - ux0) * sc)), int(round((c["y"] + c["ty"] * 18 - uy0) * sc)))
            cv2.arrowedLine(vis, p0, p1, (0, 220, 255), 2, cv2.LINE_AA, tipLength=0.25)
            cv2.circle(vis, p0, 4, (0, 0, 255), -1)
            cv2.putText(vis, f"C{c['id']}", (p0[0] + 5, p0[1] - 4), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 255, 255), 1, cv2.LINE_AA)
        ensure_parent(args.out_overlay)
        cv2.imwrite(args.out_overlay, vis)
        print(f"Saved trace overlay ({vis.shape[1]}x{vis.shape[0]} @2x, green=traced, cyan=hermite_bridge, yellow=inward_tangent) -> {args.out_overlay}")


def cmd_rotate(args):
    im = Image.open(args.input).convert("RGBA")
    im = crop_region(im, args.box)
    rot = im.rotate(args.angle, resample=Image.Resampling.BICUBIC, expand=True, fillcolor=args.bg)
    ensure_parent(args.output)
    rot.convert("RGB").save(args.output)
    print(f"Saved rotated preview ({args.angle} deg) -> {args.output}")


def cmd_ascii(args):
    """Print a compact ASCII luminance map with coordinate rulers (for text-only models)."""
    im = Image.open(args.input).convert("RGB")
    ox, oy = (args.box[0], args.box[1]) if args.box else (0, 0)
    im = crop_region(im, args.box)
    cols = min(args.cols, im.width)
    rows = max(1, int(round(im.height * (cols / im.width) * 0.5)))
    small = np.asarray(im.resize((cols, rows), Image.Resampling.NEAREST), dtype=np.float32)
    luma = 0.2126 * small[:, :, 0] + 0.7152 * small[:, :, 1] + 0.0722 * small[:, :, 2]
    ramp = " .:-=+*#%@"
    step_x = im.width / cols
    step_y = im.height / rows

    print(f"# ASCII map box=({ox},{oy},{im.width},{im.height}) grid={cols}x{rows} (ramp dark->bright: '{ramp}')")
    hdr = "     "
    for c in range(0, cols, 8):
        hdr += f"{int(round(ox + c * step_x)):<8d}"
    print(hdr)
    for r in range(rows):
        y_coord = int(round(oy + r * step_y))
        chars = "".join(ramp[min(len(ramp) - 1, int(v / 256.0 * len(ramp)))] for v in luma[r])
        print(f"{y_coord:4d} {chars}")


def cmd_stats(args):
    """Print numeric border-continuity, seam step, and interior-vs-exterior color-drift metrics."""
    arr = np.asarray(Image.open(args.input).convert("RGB"), dtype=np.float32)
    H, W, _ = arr.shape
    if args.box:
        x, y, w, h = args.box
    else:
        x, y, w, h = 0, 0, W, H
    region = arr[y:y + h, x:x + w]
    print(f"# Stats box=({x},{y},{w},{h}) mean_rgb=({region[:,:,0].mean():.1f},{region[:,:,1].mean():.1f},{region[:,:,2].mean():.1f}) std={region.std():.1f}")

    def rgb_hex(rgb):
        r, g, b = [int(np.clip(round(float(v)), 0, 255)) for v in rgb]
        return f"#{r:02x}{g:02x}{b:02x}"

    def non_ink_median(patch):
        if patch.size == 0:
            return None
        flat = patch.reshape(-1, 3)
        luma = 0.2126 * flat[:, 0] + 0.7152 * flat[:, 1] + 0.0722 * flat[:, 2]
        valid = flat[(luma >= 90.0) & (luma <= 249.0)]
        if len(valid) < 5:
            valid = flat
        return np.median(valid, axis=0)

    def side_delta(name, inside_1, outside_1, seg_bands):
        if inside_1.size == 0 or outside_1.size == 0:
            return
        d = np.abs(inside_1 - outside_1).mean(axis=(0, 1))
        print(f"  border_{name:6s}: 1px_step={d.mean():5.2f} rgb_diff=({d[0]:5.1f},{d[1]:5.1f},{d[2]:5.1f})")
        flags = []
        for s_lbl, in_b, out_b, edge_strip in seg_bands:
            mi = non_ink_median(in_b)
            mo = non_ink_median(out_b)
            if mi is None or mo is None:
                continue
            diff_v = mi - mo
            mae_s = float(np.abs(diff_v).mean())
            dl = float(diff_v.mean())
            edge_luma = (0.2126 * edge_strip[:, :, 0] + 0.7152 * edge_strip[:, :, 1] + 0.0722 * edge_strip[:, :, 2]) if edge_strip.size else np.array([255.0])
            # Fraction of columns/rows along the segment that contain dark ink near the border
            is_horiz = name in ("top", "bottom")
            ink_cols_frac = float((edge_luma < 95.0).any(axis=0).mean()) if is_horiz else float((edge_luma < 95.0).any(axis=1).mean())
            note = ""
            # Suppress drift warning only when dark ink spans >18% of the segment length
            # (meaning an oblique or parallel contour splits two different lighting/material planes across the border)
            if ink_cols_frac > 0.18:
                note = " [ink_split]"
            elif mae_s > 10.0:
                if dl > 6.0:
                    note = " [TOO PALE]"
                elif dl < -6.0:
                    note = " [TOO DARK]"
                else:
                    note = " [COLOR DRIFT]"
            elif float(edge_luma.min()) < 85.0:
                note = " [ink_ok]"
            flags.append(f"{s_lbl}:{rgb_hex(mi)}vs{rgb_hex(mo)}(d={mae_s:.1f}{note})")
        if flags:
            print(f"    band_match : " + "  |  ".join(flags))

    # Compare 2..6px interior vs 2..6px exterior (catches shading drift hidden by feathered seams
    # without excessive natural gradient drop-off)
    d0, d1 = 2, 6
    if y >= d1 and h > d1 * 2:
        segs = []
        for idx, lbl in enumerate(("L", "M", "R")):
            sx0 = x + (w * idx) // 3
            sx1 = x + (w * (idx + 1)) // 3
            segs.append((lbl, arr[y + d0:y + d1, sx0:sx1], arr[y - d1:y - d0, sx0:sx1], arr[max(0, y - 2):y + 2, sx0:sx1]))
        side_delta("top", arr[y:y + 1, x:x + w], arr[y - 1:y, x:x + w], segs)
    elif y > 0:
        side_delta("top", arr[y:y + 1, x:x + w], arr[y - 1:y, x:x + w], [])

    if y + h + d1 <= H and h > d1 * 2:
        segs = []
        for idx, lbl in enumerate(("L", "M", "R")):
            sx0 = x + (w * idx) // 3
            sx1 = x + (w * (idx + 1)) // 3
            segs.append((lbl, arr[y + h - d1:y + h - d0, sx0:sx1], arr[y + h + d0:y + h + d1, sx0:sx1], arr[y + h - 2:min(H, y + h + 2), sx0:sx1]))
        side_delta("bottom", arr[y + h - 1:y + h, x:x + w], arr[y + h:y + h + 1, x:x + w], segs)
    elif y + h < H:
        side_delta("bottom", arr[y + h - 1:y + h, x:x + w], arr[y + h:y + h + 1, x:x + w], [])

    if x >= d1 and w > d1 * 2:
        segs = []
        for idx, lbl in enumerate(("T", "M", "B")):
            sy0 = y + (h * idx) // 3
            sy1 = y + (h * (idx + 1)) // 3
            segs.append((lbl, arr[sy0:sy1, x + d0:x + d1], arr[sy0:sy1, x - d1:x - d0], arr[sy0:sy1, max(0, x - 2):x + 2]))
        side_delta("left", arr[y:y + h, x:x + 1], arr[y:y + h, x - 1:x], segs)
    elif x > 0:
        side_delta("left", arr[y:y + h, x:x + 1], arr[y:y + h, x - 1:x], [])

    if x + w + d1 <= W and w > d1 * 2:
        segs = []
        for idx, lbl in enumerate(("T", "M", "B")):
            sy0 = y + (h * idx) // 3
            sy1 = y + (h * (idx + 1)) // 3
            segs.append((lbl, arr[sy0:sy1, x + w - d1:x + w - d0], arr[sy0:sy1, x + w + d0:x + w + d1], arr[sy0:sy1, x + w - 2:min(W, x + w + 2)]))
        side_delta("right", arr[y:y + h, x + w - 1:x + w], arr[y:y + h, x + w:x + w + 1], segs)
    elif x + w < W:
        side_delta("right", arr[y:y + h, x + w - 1:x + w], arr[y:y + h, x + w:x + w + 1], [])

    # Contour crossing continuity check: every dark ink line 2px outside the box should continue 2..6px inside
    luma_full = 0.2126 * arr[:, :, 0] + 0.7152 * arr[:, :, 1] + 0.0722 * arr[:, :, 2]
    broken = []
    total_cross = 0
    for sname, slen, out_fn, in_fn in [
        ("top", w, lambda i: (x + i, y - 2), lambda i, d: (x + i, y + d)),
        ("bottom", w, lambda i: (x + i, y + h + 1), lambda i, d: (x + i, y + h - 1 - d)),
        ("left", h, lambda i: (x - 2, y + i), lambda i, d: (x + d, y + i)),
        ("right", h, lambda i: (x + w + 1, y + i), lambda i, d: (x + w - 1 - d, y + i)),
    ]:
        if slen < 6:
            continue
        p0 = out_fn(0)
        if not (0 <= p0[0] < W and 0 <= p0[1] < H):
            continue
        vals = np.array([luma_full[out_fn(i)[1], out_fn(i)[0]] for i in range(slen)], dtype=np.float32)
        dark = np.where(vals < 90.0)[0]
        runs = []
        for v in dark:
            if not runs or v > runs[-1][1] + 3:
                runs.append([int(v), int(v)])
            else:
                runs[-1][1] = int(v)
        runs = [r for r in runs if float(vals[r[0]:r[1] + 1].min()) < 75.0]
        for a_i, b_i in runs:
            mid = (a_i + b_i) // 2
            # Skip corner-grazing contours (within 6px of a box corner) that may exit immediately
            if mid < 6 or mid > slen - 7:
                continue
            total_cross += 1
            # Search inside box (1..5px inward, +-12px along border for oblique crossings) for continuing ink
            min_in = 255.0
            for d_in in (1, 2, 3, 4, 5):
                for off in range(-12, 13):
                    ii = int(np.clip(mid + off, 0, slen - 1))
                    ix, iy = in_fn(ii, d_in)
                    if 0 <= ix < W and 0 <= iy < H:
                        min_in = min(min_in, float(luma_full[iy, ix]))
            if min_in > 125.0:
                coord = f"x={x+mid}" if sname in ("top", "bottom") else f"y={y+mid}"
                broken.append(f"{sname}({coord}, min_inside_luma={min_in:.0f})")
    if broken:
        print(f"  contour_entry  : [CONTOUR BROKEN/ERASED!] {len(broken)}/{total_cross} crossings missing inside: " + ", ".join(broken))
    elif total_cross > 0:
        print(f"  contour_entry  : OK ({total_cross}/{total_cross} border ink crossings continue cleanly inside box)")

    # Optional undamaged outside-box ink erasure check when --before is provided
    if getattr(args, "before", None):
        bef = np.asarray(Image.open(args.before).convert("RGB"), dtype=np.float32)
        if bef.shape == arr.shape:
            bef_luma = 0.2126 * bef[:, :, 0] + 0.7152 * bef[:, :, 1] + 0.0722 * bef[:, :, 2]
            pad_chk = 7
            rx0, ry0 = max(0, x - pad_chk), max(0, y - pad_chk)
            rx1, ry1 = min(W, x + w + pad_chk), min(H, y + h + pad_chk)
            ring = np.ones((ry1 - ry0, rx1 - rx0), dtype=bool)
            ring[y - ry0:y + h - ry0, x - rx0:x + w - rx0] = False
            b_sub = bef_luma[ry0:ry1, rx0:rx1]
            a_sub = luma_full[ry0:ry1, rx0:rx1]
            erased = ring & (b_sub < 95.0) & ((a_sub - b_sub) > 25.0)
            n_erased = int(erased.sum())
            if n_erased > 8:
                print(f"  contour_outside: [INK ERASED!] {n_erased} undamaged ink px outside box brightened by >25 luma")
            else:
                print(f"  contour_outside: OK ({n_erased} undamaged ink px brightened outside box)")


def main():
    p = argparse.ArgumentParser(description="Iterative visual inspection utility")
    sub = p.add_subparsers(dest="cmd", required=True)

    pc = sub.add_parser("crop")
    pc.add_argument("input")
    pc.add_argument("output")
    pc.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pc.add_argument("--scale", type=float, default=1.0)
    pc.add_argument("--smooth", action="store_true")
    pc.set_defaults(func=cmd_crop)

    pg = sub.add_parser("grid")
    pg.add_argument("input")
    pg.add_argument("output")
    pg.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pg.add_argument("--step", type=int, default=50)
    pg.add_argument("--scale", type=float, default=2.0)
    pg.set_defaults(func=cmd_grid)

    pm = sub.add_parser("compare")
    pm.add_argument("before")
    pm.add_argument("after")
    pm.add_argument("output")
    pm.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pm.add_argument("--scale", type=float, default=2.0)
    pm.set_defaults(func=cmd_compare)

    pa = sub.add_parser("alpha")
    pa.add_argument("input")
    pa.add_argument("output")
    pa.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pa.add_argument("--bg", default="cyan")
    pa.add_argument("--scale", type=float, default=3.0)
    pa.set_defaults(func=cmd_alpha)

    pd = sub.add_parser("diff")
    pd.add_argument("before")
    pd.add_argument("after")
    pd.add_argument("output")
    pd.add_argument("--gain", type=float, default=6.0)
    pd.add_argument("--allow-box", type=parse_box, default=None, help="Report pixels changed outside X,Y,W,H")
    pd.set_defaults(func=cmd_diff)

    pdet = sub.add_parser("detect")
    pdet.add_argument("input")
    pdet.add_argument("--box", type=parse_box, default=None, help="Optional search ROI X,Y,W,H")
    pdet.add_argument("--luma-min", type=float, default=225.0, help="Min luma for white/translucent overlay (default: 225)")
    pdet.add_argument("--sat-max", type=float, default=30.0, help="Max RGB channel spread for overlay (default: 30)")
    pdet.add_argument("--min-area", type=int, default=200, help="Minimum rectangle area in px (default: 200)")
    pdet.add_argument("--min-side", type=int, default=14, help="Minimum rectangle width/height in px (default: 14)")
    pdet.add_argument("--fill-min", type=float, default=0.96, help="Minimum rectangular fill ratio (default: 0.96)")
    pdet.set_defaults(func=cmd_detect)

    pgh = sub.add_parser("ghost")
    pgh.add_argument("input")
    pgh.add_argument("output")
    pgh.add_argument("--box", type=parse_box, default=None, help="Optional crop X,Y,W,H")
    pgh.add_argument("--mode", choices=["unmix", "clahe"], default="unmix", help="Reveal method (default: unmix)")
    pgh.add_argument("--alpha", type=float, default=0.80, help="Estimated white veil alpha for unmix (default: 0.80)")
    pgh.add_argument("--mask-luma", type=float, default=0.0, help="Only unmix pixels with luma>=N (0=whole ROI)")
    pgh.add_argument("--mask-sat", type=float, default=35.0, help="Max RGB spread when --mask-luma is set")
    pgh.add_argument("--clip", type=float, default=6.0, help="CLAHE clip limit (default: 6.0)")
    pgh.add_argument("--scale", type=float, default=1.0)
    pgh.set_defaults(func=cmd_ghost)

    ptr = sub.add_parser("trace")
    ptr.add_argument("input")
    ptr.add_argument("--box", type=parse_box, default=None, help="Target defect box X,Y,W,H (optional if --mask-rects is provided)")
    ptr.add_argument("--mask-rects", default=None, help="Optional semicolon-separated defect rects X,Y,W,H;... for multi-box continuous tracing")
    ptr.add_argument("--patch-origin", default=None, help="Optional patch X,Y for local SVG coordinates")
    ptr.add_argument("--margin", type=int, default=40, help="Margin (px) outside box(es) to extend contour tracing into undamaged art (default: 40)")
    ptr.add_argument("--alpha", default="auto", help="White veil alpha to unmix before tracing ('auto', float 0.05..0.95, or '0' to disable)")
    ptr.add_argument("--mask-luma", type=float, default=225.0, help="(compat) ignored when full defect rect is unmixed")
    ptr.add_argument("--mask-sat", type=float, default=35.0, help="(compat) ignored when full defect rect is unmixed")
    ptr.add_argument("--step", type=int, default=16, help="Column step in px for fallback scan (default: 16)")
    ptr.add_argument("--drop-min", type=float, default=24.0, help="Minimum luma drop below local background to count as ink (default: 24)")
    ptr.add_argument("--max-jump", type=int, default=26, help="Max vertical px jump in fallback scan")
    ptr.add_argument("--out-overlay", default=None, help="Optional PNG path visualizing traced Beziers, Hermite bridges, and inward tangents")
    ptr.set_defaults(func=cmd_trace)

    pr = sub.add_parser("rotate")
    pr.add_argument("input")
    pr.add_argument("output")
    pr.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pr.add_argument("--angle", type=float, default=0.0)
    pr.add_argument("--bg", default="#828282")
    pr.set_defaults(func=cmd_rotate)

    pa2 = sub.add_parser("ascii")
    pa2.add_argument("input")
    pa2.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    pa2.add_argument("--cols", type=int, default=64)
    pa2.set_defaults(func=cmd_ascii)

    ps = sub.add_parser("stats")
    ps.add_argument("input")
    ps.add_argument("--box", type=parse_box, default=None, help="X,Y,W,H")
    ps.add_argument("--before", default=None, help="Optional original image before edit to detect outside-box ink erasure")
    ps.set_defaults(func=cmd_stats)

    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
