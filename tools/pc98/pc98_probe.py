#!/usr/bin/env python3
"""Generic PC-98 binary / archive / compression prober (stdlib only).

Replaces ad-hoc one-off Python scripts when inspecting unknown .HDF/.LDF/.PAK/.DAT
blobs. Reports:
  - file size, Shannon entropy, first 64 bytes hex/ASCII
  - known magic signatures (LZ\\x1A, MZ/EXEPACK, MThd, S98, VGM, PNG, BMP, RIFF, etc.)
  - monotonic 16-bit / 32-bit offset-table candidates at offset 0
  - embedded ASCII strings count & sample
  - likely planar/bitmap size matches (e.g. 640x400x4bpp = 128000, 320x200x4bpp = 32000)
"""

import argparse
import collections
import json
import math
import os
import re
import struct
import sys

SIGNATURES = [
    (b"LZ\x1a", "Okumura LZSS (tools/pc98/unlz.py)"),
    (b"MZ", "DOS MZ EXE"),
    (b"ZM", "DOS ZM EXE"),
    (b"MThd", "Standard MIDI"),
    (b"S98", "S98 FM log"),
    (b"Vgm ", "VGM music log"),
    (b"\x89PNG", "PNG image"),
    (b"BM", "BMP image"),
    (b"RIFF", "RIFF/WAV"),
    (b"PC98", "PC98 header"),
    (b"PI", "PC-98 PI image"),
    (b"MAG", "PC-98 MAG image"),
    (b"MAKI", "PC-98 MAKI image"),
]

COMMON_SIZES = {
    128000: "640x400 4bpp planar",
    64000: "640x200 4bpp or 320x200 8bpp",
    32000: "320x200 4bpp planar",
    96000: "640x300 4bpp planar",
    16000: "640x200 1bpp",
    128: "16x16 4bpp tile/sprite",
    256: "32x16 or 16x32 4bpp",
    512: "32x32 4bpp tile/sprite",
}


def entropy(data: bytes) -> float:
    if not data:
        return 0.0
    counts = collections.Counter(data)
    n = len(data)
    return -sum((c / n) * math.log2(c / n) for c in counts.values())


def detect_offset_table(data: bytes):
    """Heuristic: check for a small monotonic u16/u32 offset table at offset 0."""
    size = len(data)
    results = []
    for fmt, width in (("<H", 2), ("<I", 4)):
        if size < width * 4:
            continue
        vals = [struct.unpack_from(fmt, data, i * width)[0] for i in range(min(32, size // width))]
        if vals[0] == 0 and vals[1] >= 4:
            pass
        # Check monotonic non-decreasing starting inside the file
        valid = []
        for v in vals:
            if 0 < v <= size and (not valid or v >= valid[-1]):
                valid.append(v)
            else:
                break
        if len(valid) >= 4:
            first_off = valid[0]
            if first_off % width == 0 and 4 <= first_off <= 4096:
                est_entries = first_off // width
                if 2 <= est_entries <= 2048:
                    results.append({
                        "width": width * 8,
                        "estimated_entries": est_entries,
                        "first_offsets": [hex(x) for x in valid[:8]],
                    })
    return results


def detect_filename_table(data: bytes, scan_limit: int = 65536):
    """Generic heuristic: detect repeating ASCII 8.3-style filename entries at a fixed stride."""
    head = data[: min(len(data), scan_limit)]
    matches = [(m.start(), m.group(0).decode("ascii")) for m in re.finditer(rb"[A-Za-z0-9_]{1,12}\.[A-Za-z0-9]{2,4}", head)]
    if len(matches) < 4:
        return None
    deltas = [matches[i + 1][0] - matches[i][0] for i in range(len(matches) - 1)]
    # Find the dominant positive stride in a realistic directory-entry range
    stride_counts = collections.Counter(d for d in deltas if 12 <= d <= 128)
    if not stride_counts:
        return None
    stride, hits = stride_counts.most_common(1)[0]
    if hits < 3:
        return None
    # Collect the first run matching that stride
    run = []
    for i in range(len(matches) - 1):
        if matches[i + 1][0] - matches[i][0] == stride:
            if not run:
                run.append(matches[i])
            run.append(matches[i + 1])
        elif len(run) >= 4:
            break
        else:
            run = []
    if len(run) < 4:
        return None
    return {
        "first_name_offset": hex(run[0][0]),
        "stride": stride,
        "count_detected": len(run),
        "sample": [f"{hex(off)}:{name}" for off, name in run[:8]],
    }


def _rol8(b: int, n: int) -> int:
    return ((b << n) | (b >> (8 - n))) & 0xFF


def _rol16_buf(data: bytes, n: int, fmt: str) -> bytes:
    """Rotate each 16-bit word in data left by n bits (common on 16-bit x86/PC-98)."""
    even = len(data) & ~1
    if even == 0:
        return data
    vals = struct.unpack_from(f"{fmt[0]}{even // 2}{fmt[1]}", data, 0)
    mask = 0xFFFF
    out = struct.pack(
        f"{fmt[0]}{even // 2}{fmt[1]}",
        *((((v << n) | (v >> (16 - n))) & mask) for v in vals),
    )
    return out + data[even:]


def _transform_score(buf: bytes, fn_hits: int) -> tuple:
    """Rank candidate header decryptions by filename hits, clean ASCII, and sane header text."""
    # Count printable ASCII in the first 32 bytes (typically a format/version header)
    hdr_print = sum(1 for b in buf[:32] if 32 <= b < 127 or b == 0)
    # Count clean ASCII letters/digits/spaces/dots in the first 64 bytes
    head_clean = sum(1 for b in buf[:64] if b in (0, 32, 46) or 48 <= b <= 57 or 65 <= b <= 90 or 97 <= b <= 122)
    return (fn_hits, hdr_print, head_clean)


def detect_header_transform(data: bytes, scan_limit: int = 4096):
    """Generic heuristic: test simple byte/word transforms (XOR / ROL8 / ROL16 / NOT) for readable filenames."""
    head = data[: min(len(data), scan_limit)]
    if len(head) < 64:
        return None
    fn_re = re.compile(rb"[A-Za-z0-9_]{1,12}\.[A-Za-z0-9]{2,4}")
    if len(fn_re.findall(head)) >= 3:
        return None  # Already plaintext

    candidates = []
    # 1. Single-byte XOR against common padding bytes (mapped to 0x20 space or 0x00 NUL)
    counts = collections.Counter(head[:256])
    seen_xors = {0}
    for byte_val, cnt in counts.most_common(4):
        if cnt < 4:
            continue
        for target in (0x20, 0x00):
            k = byte_val ^ target
            if k not in seen_xors:
                seen_xors.add(k)
                candidates.append((f"xor=0x{k:02x}", bytes(b ^ k for b in head)))
    # 2. Byte bit rotations ROL 1..7 and bitwise NOT
    for n in range(1, 8):
        candidates.append((f"rol8={n}", bytes(_rol8(b, n) for b in head)))
    # 3. 16-bit word rotations ROL 1..15 (LE and BE; note n=1 is symmetric for LE/BE)
    for n in range(1, 16):
        candidates.append((f"rol16_le={n}", _rol16_buf(head, n, "<H")))
        if n != 1:
            candidates.append((f"rol16_be={n}", _rol16_buf(head, n, ">H")))
    candidates.append(("not", bytes(b ^ 0xFF for b in head)))

    best = None
    best_score = (0, 0, 0)
    for label, buf in candidates:
        hits = fn_re.findall(buf)
        if len(hits) < 3:
            continue
        score = _transform_score(buf, len(hits))
        if score > best_score:
            best_score = score
            dec_head = "".join(chr(b) if 32 <= b < 127 else "." for b in buf[:32])
            dec_tbl = detect_filename_table(buf, scan_limit=len(buf))
            best = {
                "transform": label,
                "filename_hits": len(hits),
                "head32_ascii": dec_head,
                "filename_table": dec_tbl,
                "sample": [h.decode("ascii") for h in hits[:6]],
            }
    return best


def probe_file(path: str) -> dict:
    data = open(path, "rb").read()
    size = len(data)
    ent = round(entropy(data[: min(size, 65536)]), 3)
    hits = []
    for sig, label in SIGNATURES:
        if data.startswith(sig):
            hits.append({"magic": sig.decode("latin1"), "label": label, "offset": "0x0"})
    if b"Packed file is corrupt" in data:
        hits.append({"magic": "EXEPACK", "label": "Microsoft EXEPACK (tools/pc98/exepack.py)", "offset": "body"})
    for sig, label in ((b"MThd", "Embedded MIDI"), (b"S98", "Embedded S98"), (b"Vgm ", "Embedded VGM")):
        pos = data.find(sig, 1)
        if pos != -1:
            hits.append({"magic": sig.decode("latin1"), "label": label, "offset": f"0x{pos:x}"})

    head = data[:64]
    hex_s = " ".join(f"{b:02x}" for b in head[:32])
    asc_s = "".join(chr(b) if 32 <= b < 127 else "." for b in head[:32])
    strings = [m.decode("ascii") for m in re.findall(rb"[ -~]{5,40}", data[: min(size, 131072)])]

    return {
        "path": path,
        "size": size,
        "entropy_head64k": ent,
        "likely_compressed": ent >= 7.2,
        "head32_hex": hex_s,
        "head32_ascii": asc_s,
        "signatures": hits,
        "offset_tables": detect_offset_table(data),
        "filename_table": detect_filename_table(data),
        "obfuscation_hint": detect_header_transform(data),
        "exact_size_hint": COMMON_SIZES.get(size),
        "ascii_strings_sample": strings[:10],
    }


def main():
    ap = argparse.ArgumentParser(description="Generic PC-98 binary / archive prober (stdlib only)")
    ap.add_argument("targets", nargs="+", help="Files or directories to probe")
    ap.add_argument("--json", dest="json_out", help="Write full JSON report to this path")
    ap.add_argument("--limit", type=int, default=40, help="Max files when scanning directories")
    args = ap.parse_args()

    files = []
    for t in args.targets:
        if os.path.isdir(t):
            for dp, _, fns in os.walk(t):
                for fn in sorted(fns):
                    files.append(os.path.join(dp, fn))
        elif os.path.isfile(t):
            files.append(t)
    # Prioritize largest files (archives / EXEs) when truncating by --limit
    if len(files) > args.limit:
        files.sort(key=lambda p: -os.path.getsize(p))
    files = files[: args.limit]

    reports = [probe_file(p) for p in files]
    if args.json_out:
        with open(args.json_out, "w") as f:
            json.dump(reports, f, indent=2)

    for r in reports:
        comp = " [COMPRESSED?]" if r["likely_compressed"] else ""
        sz_hint = f" ({r['exact_size_hint']})" if r["exact_size_hint"] else ""
        print(f"{os.path.basename(r['path'])}: {r['size']:,} B, H={r['entropy_head64k']}{comp}{sz_hint}")
        print(f"  head: {r['head32_hex']}  |{r['head32_ascii']}|")
        for s in r["signatures"]:
            print(f"  sig:  {s['label']} @ {s['offset']}")
        for ot in r["offset_tables"]:
            print(f"  tbl?: u{ot['width']} ~{ot['estimated_entries']} entries: {', '.join(ot['first_offsets'])}")
        ft = r.get("filename_table")
        if ft:
            print(f"  dir?: stride={ft['stride']} B @ {ft['first_name_offset']} ({ft['count_detected']}+ entries): {', '.join(ft['sample'])}")
        obf = r.get("obfuscation_hint")
        if obf:
            print(f"  obf?: {obf['transform']} reveals {obf['filename_hits']} filenames: {', '.join(obf['sample'])}")
            print(f"        head: |{obf['head32_ascii']}|")
            oft = obf.get("filename_table")
            if oft:
                print(f"        dir?: stride={oft['stride']} B @ {oft['first_name_offset']} ({oft['count_detected']}+ entries): {', '.join(oft['sample'][:6])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
