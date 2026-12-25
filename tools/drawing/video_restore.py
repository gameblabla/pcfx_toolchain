#!/usr/bin/env python3
"""Video lossless trimming and DIS optical-flow reference propagation.

Generalized from /tmp/rem24.py and the NightSlave lossless trim sessions.

Examples:
  video_restore.py trim in.mp4 out.mp4 --start 0.25 --end 8.0
  video_restore.py propagate in.mp4 ref.png out.mp4 --size 1280x800 --crf 12
"""
import argparse
import json
import os
import subprocess
import sys
import cv2
import numpy as np


def probe_video(path: str):
    out = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0",
        "-show_entries", "stream=width,height,r_frame_rate,nb_frames",
        "-of", "json", path,
    ])
    st = json.loads(out)["streams"][0]
    num, den = map(int, st["r_frame_rate"].split("/"))
    return int(st["width"]), int(st["height"]), num / max(1, den), int(st.get("nb_frames") or 0)


def cmd_trim(args):
    cmd = ["ffmpeg", "-y", "-v", "error"]
    if args.start is not None:
        cmd += ["-ss", str(args.start)]
    cmd += ["-i", args.input]
    if args.end is not None:
        cmd += ["-to", str(args.end)]
    cmd += ["-c", "copy", "-avoid_negative_ts", "make_zero", "-movflags", "+faststart", args.output]
    subprocess.run(cmd, check=True)
    print(f"Lossless trim -> {args.output}")


def cmd_propagate(args):
    W, H, fps, nframes = probe_video(args.input)
    out_w, out_h = map(int, args.size.lower().split("x")) if args.size else (W, H)
    ref = cv2.imread(args.ref, cv2.IMREAD_COLOR)
    if ref is None:
        sys.exit(f"Failed to read reference image {args.ref}")
    if ref.shape[1] != out_w or ref.shape[0] != out_h:
        ref = cv2.resize(ref, (out_w, out_h), interpolation=cv2.INTER_CUBIC)

    grid = np.stack(np.meshgrid(np.arange(W), np.arange(H)), 2).astype("f")
    blur = lambda a, r: cv2.GaussianBlur(a, (0, 0), r)
    clip = lambda a: np.clip(a, 0, 1)
    byte = lambda a: np.uint8(np.clip(a, 0, 255))
    gray = lambda a: cv2.cvtColor(a, cv2.COLOR_BGR2GRAY)
    warp = lambda a, m: cv2.remap(a, m, None, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
    big = lambda a: cv2.resize(a, (out_w, out_h), interpolation=cv2.INTER_CUBIC)

    preview_set = set()
    if args.preview_frames:
        preview_set = {int(x.strip()) for x in args.preview_frames.split(",") if x.strip()}
        os.makedirs(args.preview_dir, exist_ok=True)

    src = subprocess.Popen(
        ["ffmpeg", "-v", "error", "-i", args.input,
         "-vf", "scale=in_color_matrix=bt709", "-pix_fmt", "bgr24", "-f", "rawvideo", "-"],
        stdout=subprocess.PIPE,
    )
    out = None
    if not preview_set or args.encode_with_previews:
        out = subprocess.Popen(
            [
                "ffmpeg", "-y", "-v", "error",
                "-f", "rawvideo", "-pix_fmt", "bgr24", "-s", f"{out_w}x{out_h}", "-r", f"{fps:.6f}", "-i", "-",
                "-i", args.input, "-map", "0:v", "-map", "1:a?",
                "-vf", "scale=out_color_matrix=bt709",
                "-pix_fmt", "yuv420p", "-colorspace", "bt709", "-color_primaries", "bt709",
                "-color_trc", "iec61966-2-1",
                "-c:v", "libx264", "-crf", str(args.crf), "-preset", "fast",
                "-c:a", "copy", "-movflags", "+faststart", args.output,
            ],
            stdin=subprocess.PIPE,
        )

    dis = cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)
    dis.setFinestScale(0)
    prev_bad = None
    g0 = None
    frame_bytes = W * H * 3
    count = 0

    while True:
        buf = src.stdout.read(frame_bytes)
        if len(buf) < frame_bytes:
            break
        frame = np.frombuffer(buf, np.uint8).reshape(H, W, 3)
        g = blur(gray(frame), 1.25)
        if g0 is None:
            g0 = g
            out_frame = ref.copy()
        else:
            flow = blur(dis.calc(g, g0, None), 2.0)
            m = grid + flow
            delta = cv2.absdiff(g, warp(g0, m)).astype("f")
            err = cv2.blur(delta, (11, 11))
            bad = np.maximum(clip((err - 9) / 13), clip((np.abs(flow).max(2) - 35) / 16))
            bad = np.maximum(bad, clip((delta - 65) / 38))
            bad = cv2.dilate(bad, np.ones((17, 17), "uint8"))
            if prev_bad is not None:
                bad = np.maximum(bad, prev_bad * 0.84)
            prev_bad = bad
            mask = clip(1.0 - blur(bad, 4) * 1.3)

            f = frame.astype("f")
            smooth = blur(f, 1.65)
            fine = blur(f, 0.78)
            edge = clip((np.abs(gray(smooth) - gray(fine)) - 2) / 16)
            ink = clip(blur(edge, 1) * 2.5)
            a = smooth.copy()
            if not args.no_color_balance:
                # Suppress false halftone edges in cool blue water & gently balance retro cast (from rem24.py)
                ink = ink * (1.0 - clip((fine[:, :, 0] - fine[:, :, 2] - 8) / 25) * 0.95)
                cool = clip((a[:, :, 0] - a[:, :, 2] + 4) / 22)
                a += cool[:, :, None] * np.array([10, 0, -5], dtype="f")
                warm = clip((a[:, :, 2] - a[:, :, 0]) / 20) * clip((a[:, :, 2] - 152) / 62)
                a -= warm[:, :, None] * np.array([10, 5, 0], dtype="f")
            a = a * (1 - ink[:, :, None]) + (fine * 1.72 - smooth * 0.72) * ink[:, :, None]
            a = big(byte(a))
            a = cv2.addWeighted(a, 1.45, blur(a, 1.35), -0.45, 0)

            scale_xy = np.array([out_w / float(W), out_h / float(H)], dtype="f")
            r = warp(ref, (big(m) + 0.5) * scale_xy - 0.5)
            alpha = clip(big(mask))[:, :, None]
            out_frame = byte(r * alpha + a * (1.0 - alpha))

        if count in preview_set:
            p_path = os.path.join(args.preview_dir, f"preview_{count:04d}.png")
            cv2.imwrite(p_path, out_frame)
            print(f"Saved preview frame {count} -> {p_path}")
        if out is not None:
            out.stdin.write(out_frame.tobytes())
        count += 1

    src.stdout.close()
    src.wait()
    if out is not None:
        out.stdin.close()
        rc = out.wait()
        if rc != 0:
            sys.exit(f"ffmpeg encode failed with code {rc}")
        print(f"Propagated {count} frames ({out_w}x{out_h}, crf={args.crf}) -> {args.output}")
    else:
        print(f"Previewed {len(preview_set)} frames out of {count} into {args.preview_dir}")


def cmd_verify(args):
    """Verify lossless trim frame MD5 slice equivalence against source (mirrors checkc24.py)."""
    def framemd5(path):
        raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", path, "-an", "-f", "framemd5", "-"])
        return [ln.split(b",")[-1].strip() for ln in raw.splitlines() if ln and not ln.startswith(b"#")]

    src_md5 = framemd5(args.source)
    trim_md5 = framemd5(args.trimmed)
    start = args.start_frame
    end = start + len(trim_md5)
    video_ok = (end <= len(src_md5)) and (src_md5[start:end] == trim_md5)
    print(f"Video framemd5: source={len(src_md5)} trimmed={len(trim_md5)} slice=[{start}:{end}] exact_match={video_ok}")
    if args.check_audio:
        src_pcm = subprocess.check_output(["ffmpeg", "-v", "error", "-i", args.source, "-vn", "-f", "f32le", "-"])
        trim_pcm = subprocess.check_output(["ffmpeg", "-v", "error", "-i", args.trimmed, "-vn", "-f", "f32le", "-"])
        probe = trim_pcm[min(len(trim_pcm), 64000):min(len(trim_pcm), 68000)]
        pos = src_pcm.find(probe) if len(probe) >= 1024 else -1
        print(f"Audio PCM: source_bytes={len(src_pcm)} trimmed_bytes={len(trim_pcm)} probe_found_at={pos}")
    if not video_ok:
        sys.exit(1)


def main():
    p = argparse.ArgumentParser(description="Video lossless trim & optical-flow restoration")
    sub = p.add_subparsers(dest="cmd", required=True)

    pt = sub.add_parser("trim")
    pt.add_argument("input")
    pt.add_argument("output")
    pt.add_argument("--start", type=float, default=None)
    pt.add_argument("--end", type=float, default=None)
    pt.set_defaults(func=cmd_trim)

    pp = sub.add_parser("propagate")
    pp.add_argument("input")
    pp.add_argument("ref")
    pp.add_argument("output")
    pp.add_argument("--size", default=None, help="Output WxH (defaults to input)")
    pp.add_argument("--crf", type=int, default=12)
    pp.add_argument("--no-color-balance", action="store_true", help="Disable rem24.py cool-water edge suppression & cast balance")
    pp.add_argument("--preview-frames", default=None, help="Comma-separated frame indices to dump PNGs instead of encoding (e.g. 0,40,144,216)")
    pp.add_argument("--preview-dir", default="/tmp", help="Directory for --preview-frames PNGs")
    pp.add_argument("--encode-with-previews", action="store_true", help="Also encode output video when --preview-frames is set")
    pp.set_defaults(func=cmd_propagate)

    pv = sub.add_parser("verify")
    pv.add_argument("source")
    pv.add_argument("trimmed")
    pv.add_argument("--start-frame", type=int, default=0, help="Expected first frame index in source")
    pv.add_argument("--check-audio", action="store_true", help="Also check decoded f32le PCM slice alignment")
    pv.set_defaults(func=cmd_verify)

    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
