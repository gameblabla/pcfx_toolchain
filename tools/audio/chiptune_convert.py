#!/usr/bin/env python3
"""Offline chiptune/audio conversion helper for PC-FX homebrew.

Converts source audio (WAV/FLAC/OGG/MP3 or any ffmpeg-supported format rendered
from VGM/PMD/FMP/MOD/SPC/NSF/S98) into PC-FX-ready assets:
  - inspect      Report peak, RMS, DC offset, clipping, and KRAM word budget.
  - to-cdda      Export 44.1 kHz 16-bit stereo PCM WAV ready for CDDA_DIR.
  - to-adpcm     Resample to KING ADPCM rate (31469 / 15734 Hz) and encode if
                 king-adpcm-enc or king-adpcm-beam is available.
  - to-sfx-bank  Pack multiple SFX into one binary bank + C header with asserts.
  - find-loop    Suggest a low-error seamless loop point for multi-loop BGM.

Uses Python stdlib + ffmpeg (optional numpy for faster/richer analysis).
"""

import argparse
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

try:
    import numpy as np
except ImportError:
    np = None

# PC-FX KING ADPCM rates: master clock / 682.5 ~= 31468.5 Hz (525 samples/field)
ADPCM_RATES = {
    0: 31469,
    1: 15734,
}
BEAM_RATE = 31469  # king-adpcm-beam hears every output sample, whatever the rate code
KRAM_PAGE_WORDS = 0x40000  # 262,144 16-bit words per page in 4-Mbit mode


def find_repo_root() -> Path:
    return Path(__file__).resolve().parents[2]


def find_adpcm_encoder(prefer: str) -> tuple[str, Path] | tuple[None, None]:
    root = find_repo_root()
    candidates = []
    if prefer == "beam":
        candidates = [
            ("beam", root / "toolchain/bin/king-adpcm-beam"),
            ("beam", shutil.which("king-adpcm-beam")),
            ("greedy", root / "toolchain/bin/king-adpcm-enc"),
            ("greedy", shutil.which("king-adpcm-enc")),
        ]
    else:
        candidates = [
            ("greedy", root / "toolchain/bin/king-adpcm-enc"),
            ("greedy", shutil.which("king-adpcm-enc")),
            ("beam", root / "toolchain/bin/king-adpcm-beam"),
            ("beam", shutil.which("king-adpcm-beam")),
        ]
    for kind, path in candidates:
        if path and Path(path).is_file() and os.access(path, os.X_OK):
            return kind, Path(path)
    return None, None


def run_ffmpeg_to_wav(
    src: Path,
    dst: Path,
    sample_rate: int,
    channels: int,
    trim_start: float = 0.0,
    duration: float | None = None,
    dc_remove: bool = False,
    loop_fade: float = 0.0,
) -> None:
    if not shutil.which("ffmpeg"):
        raise RuntimeError("ffmpeg not found in PATH")
    cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error"]
    if trim_start > 0:
        cmd += ["-ss", f"{trim_start:.6f}"]
    cmd += ["-i", str(src)]
    if duration is not None:
        cmd += ["-t", f"{duration:.6f}"]
    filters = []
    if dc_remove:
        filters.append("highpass=f=20")
    if loop_fade > 0 and duration is not None and duration > loop_fade:
        fade_start = max(0.0, duration - loop_fade)
        filters.append(f"afade=t=out:st={fade_start:.6f}:d={loop_fade:.6f}")
    if filters:
        cmd += ["-af", ",".join(filters)]
    cmd += [
        "-ar", str(sample_rate),
        "-ac", str(channels),
        "-c:a", "pcm_s16le",
        str(dst),
    ]
    subprocess.run(cmd, check=True)


def read_wav_s16(path: Path) -> tuple[int, int, list[int]]:
    with wave.open(str(path), "rb") as w:
        ch = w.getnchannels()
        sw = w.getsampwidth()
        sr = w.getframerate()
        frames = w.getnframes()
        raw = w.readframes(frames)
    if sw != 2:
        raise ValueError(f"{path}: expected 16-bit PCM WAV, got {sw * 8}-bit")
    samples = list(struct.unpack(f"<{len(raw) // 2}h", raw))
    return sr, ch, samples


def write_wav_s16(path: Path, sr: int, ch: int, samples: list[int]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(ch)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(struct.pack(f"<{len(samples)}h", *samples))


def analyze_samples(samples: list[int], ch: int) -> dict:
    if not samples:
        return {"peak": 0, "peak_db": -99.0, "rms_db": -99.0, "dc": 0.0, "clips": 0}
    if np is not None:
        arr = np.asarray(samples, dtype=np.float64)
        peak = float(np.max(np.abs(arr)))
        rms = float(np.sqrt(np.mean(arr * arr)))
        dc = float(np.mean(arr))
        clips = int(np.sum(np.abs(arr) >= 32767))
        per_ch = []
        if ch > 1:
            mat = arr.reshape(-1, ch)
            for c in range(ch):
                c_rms = float(np.sqrt(np.mean(mat[:, c] * mat[:, c])))
                per_ch.append(20.0 * math.log10(c_rms / 32768.0) if c_rms > 0 else -99.0)
    else:
        peak = max(abs(x) for x in samples)
        rms = math.sqrt(sum(x * x for x in samples) / len(samples))
        dc = sum(samples) / len(samples)
        clips = sum(1 for x in samples if abs(x) >= 32767)
        per_ch = []
        if ch > 1:
            for c in range(ch):
                chan = samples[c::ch]
                c_rms = math.sqrt(sum(x * x for x in chan) / len(chan))
                per_ch.append(20.0 * math.log10(c_rms / 32768.0) if c_rms > 0 else -99.0)
    peak_db = 20.0 * math.log10(peak / 32768.0) if peak > 0 else -99.0
    rms_db = 20.0 * math.log10(rms / 32768.0) if rms > 0 else -99.0
    return {
        "peak": int(peak),
        "peak_db": peak_db,
        "rms_db": rms_db,
        "dc": dc,
        "clips": clips,
        "ch_rms_db": per_ch,
    }


def normalize_samples(samples: list[int], target_dbfs: float) -> list[int]:
    if not samples:
        return samples
    peak = max(abs(x) for x in samples)
    if peak == 0:
        return samples
    target_amp = 32767.0 * (10.0 ** (target_dbfs / 20.0))
    gain = target_amp / float(peak)
    return [max(-32768, min(32767, int(round(x * gain)))) for x in samples]


def adpcm_words_for_samples(n_samples: int, n_channels: int) -> int:
    # KING ADPCM stores 4 samples per 16-bit word per channel (4-bit nibbles)
    words_per_ch = (n_samples + 3) // 4
    return words_per_ch * n_channels


def ensure_wav(src: Path, tmp_dir: Path) -> Path:
    if src.suffix.lower() == ".wav":
        try:
            with wave.open(str(src), "rb") as w:
                if w.getsampwidth() == 2:
                    return src
        except wave.Error:
            pass
    out = tmp_dir / "decoded.wav"
    cmd = [
        "ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-i", str(src), "-c:a", "pcm_s16le", str(out),
    ]
    subprocess.run(cmd, check=True)
    return out


def cmd_inspect(args: argparse.Namespace) -> int:
    src = Path(args.input)
    with tempfile.TemporaryDirectory() as td:
        wav_path = ensure_wav(src, Path(td))
        sr, ch, samples = read_wav_s16(wav_path)
    frames = len(samples) // ch
    dur = frames / sr if sr > 0 else 0.0
    stats = analyze_samples(samples, ch)
    print(f"File:        {src}")
    print(f"Format:      {sr} Hz, {ch} ch, 16-bit PCM, {frames} frames ({dur:.3f} s)")
    print(f"Peak:        {stats['peak']} ({stats['peak_db']:.2f} dBFS)")
    print(f"RMS:         {stats['rms_db']:.2f} dBFS")
    if stats["ch_rms_db"]:
        ch_str = ", ".join(f"ch{i}={v:.2f} dBFS" for i, v in enumerate(stats["ch_rms_db"]))
        print(f"Channel RMS: {ch_str}")
    print(f"DC offset:   {stats['dc']:.2f} LSB")
    print(f"Clipped:     {stats['clips']} samples")
    for rate_code, target_sr in ADPCM_RATES.items():
        est_frames = int(math.ceil(dur * target_sr))
        words = adpcm_words_for_samples(est_frames, ch)
        pct = 100.0 * words / KRAM_PAGE_WORDS
        print(
            f"ADPCM rate {rate_code} ({target_sr} Hz, {ch}ch): "
            f"~{words} words ({words * 2} B, {pct:.1f}% of one 262,144-word KRAM page)"
        )
    return 0


def cmd_to_cdda(args: argparse.Namespace) -> int:
    src = Path(args.input)
    dst = Path(args.output)
    with tempfile.TemporaryDirectory() as td:
        tmp_wav = Path(td) / "cdda.wav"
        run_ffmpeg_to_wav(
            src,
            tmp_wav,
            sample_rate=44100,
            channels=2,
            trim_start=args.trim_start,
            duration=args.duration,
            dc_remove=args.dc_remove,
            loop_fade=args.loop_fade,
        )
        sr, ch, samples = read_wav_s16(tmp_wav)
    if args.normalize is not None:
        samples = normalize_samples(samples, args.normalize)
    write_wav_s16(dst, sr, ch, samples)
    stats = analyze_samples(samples, ch)
    dur = (len(samples) // ch) / sr
    print(f"Wrote CD-DA WAV: {dst} ({dur:.3f} s, 44100 Hz stereo, peak {stats['peak_db']:.2f} dBFS, rms {stats['rms_db']:.2f} dBFS)")
    return 0


def encode_s16le_to_adpcm(
    kind: str,
    exe: Path,
    s16_path: Path,
    out_path: Path,
    rate: int,
) -> None:
    """The beam encoder's input is at BEAM_RATE (encoder_input_rate), a multiple of
    4 << rate samples long, and must end in silence for --land."""
    if kind == "greedy":
        with s16_path.open("rb") as fin, out_path.open("wb") as fout:
            subprocess.run([str(exe), str(rate)], stdin=fin, stdout=fout, check=True)
    else:
        raw = s16_path.read_bytes()
        pcm = list(struct.unpack(f"<{len(raw) // 2}h", raw))
        fade = min(len(pcm), 160)
        for i in range(fade):  # 5 ms, so that the decoder can end where a reset leaves it
            pcm[len(pcm) - fade + i] = int(pcm[len(pcm) - fade + i] * (fade - 1 - i) / fade)
        pcm += [0] * (128 << rate)
        pcm += [0] * (-len(pcm) % (4 << rate))
        with out_path.open("wb") as fout:
            subprocess.run([str(exe), str(rate), "--land"], input=struct.pack(f"<{len(pcm)}h", *pcm), stdout=fout, check=True)


def encoder_input_rate(kind: str | None, rate: int) -> int:
    return BEAM_RATE if kind == "beam" else ADPCM_RATES[rate]


def cmd_to_adpcm(args: argparse.Namespace) -> int:
    src = Path(args.input)
    prefix = Path(args.output_prefix)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    kind, exe = find_adpcm_encoder(args.encoder)
    target_sr = encoder_input_rate(kind, args.rate)
    ch = 1 if args.mono else 2

    with tempfile.TemporaryDirectory() as td:
        tmp_wav = Path(td) / "adpcm.wav"
        run_ffmpeg_to_wav(
            src,
            tmp_wav,
            sample_rate=target_sr,
            channels=ch,
            trim_start=args.trim_start,
            duration=args.duration,
            dc_remove=args.dc_remove,
        )
        sr, got_ch, samples = read_wav_s16(tmp_wav)
    if args.normalize is not None:
        samples = normalize_samples(samples, args.normalize)

    ch_names = ["m"] if got_ch == 1 else ["l", "r"]
    raw_paths = []
    frames = len(samples) // got_ch
    for c, tag in enumerate(ch_names):
        ch_samples = samples[c::got_ch]
        raw_path = Path(f"{prefix}_{tag}.s16le")
        raw_path.write_bytes(struct.pack(f"<{len(ch_samples)}h", *ch_samples))
        raw_paths.append((tag, raw_path))

    total_words = 0
    for tag, raw_path in raw_paths:
        if exe is not None:
            out_bin = Path(f"{prefix}_{tag}.adpcm")
            encode_s16le_to_adpcm(kind, exe, raw_path, out_bin, args.rate)
            words = out_bin.stat().st_size // 2
            total_words += words
            print(f"Encoded ({kind}): {out_bin} ({words} words, {out_bin.stat().st_size} B)")
        else:
            words = adpcm_words_for_samples(frames, 1)
            total_words += words
            print(f"Prepared raw s16le: {raw_path} ({frames} samples, ~{words} ADPCM words)")

    if exe is None:
        root = find_repo_root()
        print(
            "No ADPCM encoder binary found in toolchain/bin/ or PATH.\n"
            f"Build one with:\n"
            f"  gcc -O2 -o toolchain/bin/king-adpcm-enc {root / 'tools/rainbow/king_adpcm_enc.c'} -lm\n"
            f"  gcc -O2 -o toolchain/bin/king-adpcm-beam {root / 'tools/rainbow/king_adpcm_beam.c'} -lm"
        )

    pct = 100.0 * total_words / KRAM_PAGE_WORDS
    print(f"Total KRAM: {total_words} / {KRAM_PAGE_WORDS} words ({pct:.1f}% of one page)")
    if total_words > KRAM_PAGE_WORDS:
        print("WARNING: exceeds one 262,144-word KRAM page — use CD streaming or lower rate!", file=sys.stderr)
    return 0


def sanitize_ident(name: str) -> str:
    ident = re.sub(r"[^A-Za-z0-9_]", "_", name).upper()
    if ident and ident[0].isdigit():
        ident = "SFX_" + ident
    return ident or "SFX"


def cmd_to_sfx_bank(args: argparse.Namespace) -> int:
    out_bin = Path(args.output_bin)
    out_h = Path(args.output_header)
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_h.parent.mkdir(parents=True, exist_ok=True)
    target_sr = ADPCM_RATES[args.rate]
    kind, exe = find_adpcm_encoder(args.encoder)

    entries = []
    bank_bytes = bytearray()
    with tempfile.TemporaryDirectory() as td:
        for idx, inp in enumerate(args.inputs):
            src = Path(inp)
            tmp_wav = Path(td) / f"sfx_{idx}.wav"
            run_ffmpeg_to_wav(src, tmp_wav, sample_rate=encoder_input_rate(kind, args.rate), channels=1, dc_remove=True)
            _, _, samples = read_wav_s16(tmp_wav)
            if args.normalize is not None:
                samples = normalize_samples(samples, args.normalize)
            raw_path = Path(td) / f"sfx_{idx}.s16le"
            raw_path.write_bytes(struct.pack(f"<{len(samples)}h", *samples))

            if exe is not None:
                enc_path = Path(td) / f"sfx_{idx}.adpcm"
                encode_s16le_to_adpcm(kind, exe, raw_path, enc_path, args.rate)
                payload = enc_path.read_bytes()
                fmt = f"ADPCM({kind})"
            else:
                payload = raw_path.read_bytes()
                fmt = "PCM_S16LE_FALLBACK"

            # Pad to even 16-bit word boundary (and 256-word start alignment for KING)
            while (len(bank_bytes) // 2) % 256 != 0:
                bank_bytes += b"\x00\x00"
            start_word = len(bank_bytes) // 2
            bank_bytes += payload
            if len(bank_bytes) % 2 != 0:
                bank_bytes += b"\x00"
            end_word = len(bank_bytes) // 2
            entries.append((sanitize_ident(src.stem), start_word, end_word, fmt))

    out_bin.write_bytes(bank_bytes)
    total_words = len(bank_bytes) // 2

    lines = [
        "/* Auto-generated by tools/audio/chiptune_convert.py to-sfx-bank */",
        "#ifndef SFX_BANK_H",
        "#define SFX_BANK_H",
        "",
        f"#define SFX_RATE_CODE {args.rate}",
        f"#define SFX_SAMPLE_RATE {target_sr}",
        f"#define SFX_BANK_WORDS {total_words}u",
        f"#define SFX_BANK_BYTES {len(bank_bytes)}u",
        f"#define SFX_COUNT {len(entries)}u",
        "",
        "typedef struct { unsigned int start_word; unsigned int end_word; } SfxEntry;",
        "",
    ]
    for i, (ident, start_w, end_w, fmt) in enumerate(entries):
        lines.append(f"#define SFX_{ident} {i}u /* {fmt}: {end_w - start_w} words */")
    lines += [
        "",
        "static const SfxEntry sfx_table[SFX_COUNT] = {",
    ]
    for ident, start_w, end_w, _ in entries:
        lines.append(f"    {{ {start_w}u, {end_w}u }}, /* {ident} */")
    lines += [
        "};",
        "",
        "_Static_assert(SFX_BANK_WORDS <= 0x40000u, \"SFX bank exceeds one 262,144-word KRAM page\");",
        "",
        "#endif /* SFX_BANK_H */",
        "",
    ]
    out_h.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote SFX bank: {out_bin} ({total_words} words, {len(bank_bytes)} B) and header {out_h}")
    if exe is None:
        print("NOTE: no ADPCM encoder binary found; bank contains raw 16-bit PCM fallback.", file=sys.stderr)
    return 0


def cmd_find_loop(args: argparse.Namespace) -> int:
    if np is None:
        raise RuntimeError("find-loop requires numpy")
    src = Path(args.input)
    with tempfile.TemporaryDirectory() as td:
        wav_path = ensure_wav(src, Path(td))
        sr, ch, samples = read_wav_s16(wav_path)
    arr = np.asarray(samples, dtype=np.float32).reshape(-1, ch).mean(axis=1)
    n = len(arr)
    win = max(256, int(sr * 0.25))
    min_len = int(sr * args.min_len)
    if n < min_len + win * 2:
        raise ValueError("Input too short for requested --min-len")
    anchor_pos = int(n * 0.15)
    anchor = arr[anchor_pos : anchor_pos + win]
    anchor_norm = float(np.linalg.norm(anchor)) + 1e-9

    step = max(64, sr // 100)
    best_score = -1.0
    best_pos = anchor_pos + min_len
    for pos in range(anchor_pos + min_len, n - win, step):
        cand = arr[pos : pos + win]
        denom = anchor_norm * (float(np.linalg.norm(cand)) + 1e-9)
        score = float(np.dot(anchor, cand)) / denom
        if score > best_score:
            best_score = score
            best_pos = pos

    print(f"Anchor:     sample {anchor_pos} ({anchor_pos / sr:.3f} s)")
    print(f"Best loop:  sample {best_pos} ({best_pos / sr:.3f} s), length {(best_pos - anchor_pos) / sr:.3f} s")
    print(f"Similarity: {best_score:.4f} (closer to 1.0 = cleaner loop)")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Offline chiptune/audio converter for PC-FX")
    sub = p.add_subparsers(dest="cmd", required=True)

    pi = sub.add_parser("inspect", help="Inspect audio levels and PC-FX KRAM cost")
    pi.add_argument("input")
    pi.set_defaults(func=cmd_inspect)

    pc = sub.add_parser("to-cdda", help="Export 44.1 kHz 16-bit stereo PCM WAV for CDDA_DIR")
    pc.add_argument("input")
    pc.add_argument("output")
    pc.add_argument("--normalize", type=float, default=-1.0, help="Peak dBFS target")
    pc.add_argument("--trim-start", type=float, default=0.0)
    pc.add_argument("--duration", type=float, default=None)
    pc.add_argument("--loop-fade", type=float, default=0.0)
    pc.add_argument("--dc-remove", action="store_true")
    pc.set_defaults(func=cmd_to_cdda)

    pa = sub.add_parser("to-adpcm", help="Resample and encode for KING ADPCM")
    pa.add_argument("input")
    pa.add_argument("output_prefix")
    pa.add_argument("--rate", type=int, choices=[0, 1], default=0, help="0=31469 Hz, 1=15734 Hz")
    pa.add_argument("--mono", action="store_true")
    pa.add_argument("--stereo", action="store_true")
    pa.add_argument("--encoder", choices=["beam", "greedy"], default="beam")
    pa.add_argument("--normalize", type=float, default=-1.0)
    pa.add_argument("--trim-start", type=float, default=0.0)
    pa.add_argument("--duration", type=float, default=None)
    pa.add_argument("--dc-remove", action="store_true")
    pa.set_defaults(func=cmd_to_adpcm)

    ps = sub.add_parser("to-sfx-bank", help="Pack SFX WAVs into one bank + C header")
    ps.add_argument("inputs", nargs="+")
    ps.add_argument("output_bin")
    ps.add_argument("output_header")
    ps.add_argument("--rate", type=int, choices=[0, 1], default=1)
    ps.add_argument("--encoder", choices=["beam", "greedy"], default="beam")
    ps.add_argument("--normalize", type=float, default=-1.0)
    ps.set_defaults(func=cmd_to_sfx_bank)

    pl = sub.add_parser("find-loop", help="Suggest a seamless loop point in a multi-loop capture")
    pl.add_argument("input")
    pl.add_argument("--min-len", type=float, default=5.0)
    pl.set_defaults(func=cmd_find_loop)

    return p


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    try:
        return args.func(args)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
