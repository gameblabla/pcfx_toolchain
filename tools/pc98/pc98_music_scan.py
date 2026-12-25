#!/usr/bin/env python3
"""Generic PC-98 music scanner and embedded MIDI/S98/VGM/PMD helper.

Stdlib only. No game-specific offsets, filenames, or archive tables.

Subcommands:
  scan PATH              Scan a file or extracted directory for MIDI, S98, VGM, and PMD cues
  extract-midi FILE -o D Carve every valid embedded SMF (MThd + ntrks*MTrk) out of a binary/pack
  pmd-info FILE          Inspect a standalone PMD (.M/.M2/.MZ) header & metadata strings
"""

import argparse
import os
import struct
import sys

MUSIC_EXTS = {
    ".m", ".m2", ".mz", ".mid", ".midi", ".rmi", ".s98", ".vgm", ".vgz",
    ".opi", ".ozi", ".ovi", ".mdt", ".ff", ".efc", ".mus", ".bgm",
}


def parse_smf_at(data: bytes, off: int):
    """If data[off:] starts with a valid Standard MIDI File, return metadata dict."""
    if off + 14 > len(data) or data[off : off + 4] != b"MThd":
        return None
    hdr_len = struct.unpack_from(">I", data, off + 4)[0]
    if hdr_len < 6 or off + 8 + hdr_len > len(data):
        return None
    fmt, ntrks, division = struct.unpack_from(">HHH", data, off + 8)
    if fmt not in (0, 1, 2) or ntrks == 0 or ntrks > 256:
        return None
    pos = off + 8 + hdr_len
    for _ in range(ntrks):
        if pos + 8 > len(data) or data[pos : pos + 4] != b"MTrk":
            return None
        trk_len = struct.unpack_from(">I", data, pos + 4)[0]
        if pos + 8 + trk_len > len(data):
            return None
        pos += 8 + trk_len
    return {
        "offset": off,
        "length": pos - off,
        "format": fmt,
        "tracks": ntrks,
        "division": division,
    }


def scan_embedded_headers(data: bytes) -> list:
    hits = []
    # 1. Standard MIDI Files (MThd)
    idx = 0
    while True:
        idx = data.find(b"MThd", idx)
        if idx < 0:
            break
        info = parse_smf_at(data, idx)
        if info:
            hits.append(("MIDI", info["offset"], info["length"],
                         f"fmt={info['format']} trk={info['tracks']} div={info['division']}"))
            idx += info["length"]
        else:
            idx += 4

    # 2. S98 (S980..S983)
    for sig in (b"S981", b"S982", b"S983", b"S980"):
        idx = 0
        while True:
            idx = data.find(sig, idx)
            if idx < 0:
                break
            if idx + 0x20 <= len(data):
                timer_info = struct.unpack_from("<I", data, idx + 4)[0]
                if timer_info < 10_000_000:
                    hits.append((sig.decode("ascii"), idx, 0, f"timer_num={timer_info}"))
            idx += 4

    # 3. VGM ("Vgm ")
    idx = 0
    while True:
        idx = data.find(b"Vgm ", idx)
        if idx < 0:
            break
        if idx + 0x40 <= len(data):
            eof_rel = struct.unpack_from("<I", data, idx + 4)[0]
            ver = struct.unpack_from("<I", data, idx + 8)[0]
            length = eof_rel + 4 if 0x40 <= eof_rel + 4 <= len(data) - idx else 0
            if length > 0 and 0x100 <= ver <= 0x200:
                hits.append(("VGM", idx, length, f"ver={ver:x}"))
                idx += length
                continue
        idx += 4

    # 4. PMD driver/module signature strings
    for sig in (b"PMD", b"PMDB2", b"PMD86"):
        if sig in data:
            hits.append(("SIG:" + sig.decode("ascii"), data.find(sig), 0, "driver/header string"))

    hits.sort(key=lambda x: x[1])
    return hits


def cmd_scan(args):
    targets = []
    if os.path.isdir(args.path):
        for root, _, files in os.walk(args.path):
            for fn in sorted(files):
                targets.append(os.path.join(root, fn))
    else:
        targets.append(args.path)

    found = 0
    for path in targets:
        rel = os.path.relpath(path, args.path) if os.path.isdir(args.path) else path
        ext = os.path.splitext(path)[1].lower()
        try:
            data = open(path, "rb").read()
        except OSError:
            continue
        if ext in MUSIC_EXTS:
            print(f"[EXT]  {rel} ({len(data)} bytes)")
            found += 1
        hits = scan_embedded_headers(data)
        for kind, off, length, detail in hits[: args.max_per_file]:
            if kind.startswith("SIG:") and not args.include_strings:
                continue
            len_s = f" len={length}" if length else ""
            print(f"[{kind:4s}] {rel} @ 0x{off:x}{len_s} ({detail})")
            found += 1
        if len(hits) > args.max_per_file:
            print(f"  ... ({len(hits) - args.max_per_file} more hits in {rel})")

    if found == 0:
        print("No MIDI/S98/VGM/PMD extensions or embedded headers found (try --include-strings for driver cues).")
    return 0


def cmd_extract_midi(args):
    data = open(args.file, "rb").read()
    os.makedirs(args.out, exist_ok=True)
    idx = 0
    count = 0
    while True:
        idx = data.find(b"MThd", idx)
        if idx < 0:
            break
        info = parse_smf_at(data, idx)
        if not info:
            idx += 4
            continue
        out_path = os.path.join(args.out, f"track_{count:03d}_0x{idx:x}.mid")
        with open(out_path, "wb") as f:
            f.write(data[idx : idx + info["length"]])
        print(f"Extracted {out_path} ({info['length']} bytes, fmt={info['format']}, trk={info['tracks']}, div={info['division']})")
        count += 1
        idx += info["length"]
    print(f"Total MIDI files extracted: {count}")
    return 0 if count > 0 else 1


def cmd_pmd_info(args):
    data = open(args.file, "rb").read()
    if len(data) < 0x1A:
        print("ERROR: file too small for PMD header", file=sys.stderr)
        return 1
    ver = data[0]
    # Standard PMD .M/.M2 starts with version byte + 12 LE u16 channel/table offsets (0x01..0x18).
    ptrs = struct.unpack_from("<12H", data, 1)
    # Basic sanity check: offsets should be non-zero for active channels and inside file length.
    in_bounds = sum(1 for p in ptrs if 0 < p < len(data))
    print(f"File: {args.file} ({len(data)} bytes)")
    print(f"Header byte[0] (PMD version/mode): 0x{ver:02x}")
    print(f"Channel/table pointers (u16 LE, {in_bounds}/12 in bounds):")
    labels = ["A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "R/V"]
    for lbl, p in zip(labels, ptrs):
        mark = "ok" if 0 < p < len(data) else "--"
        print(f"  {lbl:3s}: 0x{p:04x} ({mark})")
    # Look for trailing null-terminated Shift-JIS memo strings if present.
    tail = data[max(0, len(data) - 256) :]
    strs = [s.decode("cp932", errors="ignore").strip() for s in tail.split(b"\x00")]
    strs = [s for s in strs if len(s) >= 4 and all(ord(c) >= 0x20 or c in "\t" for c in s)]
    if strs:
        print("Trailing printable strings (Shift-JIS candidates):")
        for s in strs[-6:]:
            print(f"  {s}")
    return 0


def main():
    ap = argparse.ArgumentParser(description="Generic PC-98 PMD/MIDI/S98/VGM scanner and MIDI extractor")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_scan = sub.add_parser("scan", help="Scan file or directory for PC-98 music files/headers")
    p_scan.add_argument("path")
    p_scan.add_argument("--max-per-file", type=int, default=16)
    p_scan.add_argument("--include-strings", action="store_true", help="Also report PMD/PMDB2/PMD86 strings")

    p_ext = sub.add_parser("extract-midi", help="Extract embedded Standard MIDI Files (MThd..MTrk)")
    p_ext.add_argument("file")
    p_ext.add_argument("-o", "--out", required=True)

    p_pmd = sub.add_parser("pmd-info", help="Inspect a standalone PMD (.M/.M2/.MZ) header")
    p_pmd.add_argument("file")

    args = ap.parse_args()
    if args.cmd == "scan":
        return cmd_scan(args)
    if args.cmd == "extract-midi":
        return cmd_extract_midi(args)
    if args.cmd == "pmd-info":
        return cmd_pmd_info(args)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
