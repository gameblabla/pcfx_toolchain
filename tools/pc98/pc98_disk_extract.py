#!/usr/bin/env python3
"""Generic PC-98 disk image inspector and FAT12/FAT16 extractor.

Supports:
  - .hdi (Anex86 hard disk image: 32-byte LE header + raw PC-98 disk)
  - .fdi (Anex86 floppy disk image: 4096-byte header + raw floppy)
  - .hdm / .img / .raw (headerless floppy/raw FAT image)

Uses only the Python standard library. No game-specific offsets or assumptions.

Examples:
  pc98_disk_extract.py info game.hdi
  pc98_disk_extract.py ls game.hdi
  pc98_disk_extract.py extract game.hdi -o build/extracted
"""

import argparse
import collections
import os
import struct
import sys


def detect_container(data: bytes, path: str) -> dict:
    ext = os.path.splitext(path)[1].lower()
    if ext == ".hdi" and len(data) >= 0x20:
        _, hdd_type, hdr_size, hdd_size, sec_size, spt, heads, cyls = struct.unpack_from("<8I", data, 0)
        if 0 < hdr_size <= 0x10000 and sec_size in (256, 512, 1024) and hdr_size < len(data):
            return {
                "kind": "hdi",
                "hdr_size": hdr_size,
                "hdd_type": hdd_type,
                "hdd_size": hdd_size,
                "sec_size": sec_size,
                "spt": spt,
                "heads": heads,
                "cyls": cyls,
            }
    if ext == ".fdi" and len(data) >= 0x20:
        _, fdd_type, hdr_size, fdd_size, sec_size, spt, heads, cyls = struct.unpack_from("<8I", data, 0)
        if 0 < hdr_size <= 0x10000 and sec_size in (256, 512, 1024, 2048) and hdr_size < len(data):
            return {
                "kind": "fdi",
                "hdr_size": hdr_size,
                "hdd_type": fdd_type,
                "hdd_size": fdd_size,
                "sec_size": sec_size,
                "spt": spt,
                "heads": heads,
                "cyls": cyls,
            }
    return {"kind": "raw", "hdr_size": 0, "sec_size": 512, "spt": 0, "heads": 0, "cyls": 0}


def parse_bpb(buf: bytes, off: int):
    if off < 0 or off + 36 > len(buf):
        return None
    bps, spc, res, nfats, nroot, tot16, media, spf = struct.unpack_from("<HBHBHHBH", buf, off + 11)
    tot32 = struct.unpack_from("<I", buf, off + 32)[0]
    if bps not in (256, 512, 1024, 2048):
        return None
    if spc not in (1, 2, 4, 8, 16, 32, 64, 128):
        return None
    if nfats not in (1, 2) or nroot == 0 or res == 0 or spf == 0:
        return None
    if media not in (0xF0, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF):
        return None
    fat_off = off + res * bps
    root_sectors = (nroot * 32 + bps - 1) // bps
    root_off = fat_off + nfats * spf * bps
    data_off = root_off + root_sectors * bps
    if fat_off + 3 > len(buf) or data_off >= len(buf):
        return None
    # FAT entry 0 low byte is a valid DOS media descriptor (PC-98 MS-DOS sometimes writes 0xFE
    # in FAT even when BPB media is 0xF8), followed by 0xFF.
    if buf[fat_off] < 0xF0 or buf[fat_off + 1] != 0xFF:
        return None
    total_sectors = tot16 if tot16 != 0 else tot32
    if total_sectors == 0:
        total_sectors = (len(buf) - off) // bps
    data_sectors = max(0, total_sectors - res - nfats * spf - root_sectors)
    num_clusters = data_sectors // spc
    fat_bits = 12 if num_clusters < 4085 else 16
    return {
        "part_off": off,
        "bps": bps,
        "spc": spc,
        "res": res,
        "nfats": nfats,
        "nroot": nroot,
        "media": media,
        "spf": spf,
        "total_sectors": total_sectors,
        "fat_off": fat_off,
        "root_off": root_off,
        "root_sectors": root_sectors,
        "data_off": data_off,
        "num_clusters": num_clusters,
        "fat_bits": fat_bits,
        "cluster_bytes": bps * spc,
    }


def find_partitions(buf: bytes, meta: dict) -> list:
    parts = []
    seen = set()

    def try_off(off: int):
        if off in seen:
            return
        bpb = parse_bpb(buf, off)
        if bpb:
            seen.add(off)
            parts.append(bpb)

    # 1. Superfloppy / unpartitioned image right at offset 0.
    try_off(0)

    # 2. PC-98 partition table entries (up to 16 entries, 32 bytes each at sector 1).
    sec = meta.get("sec_size") or 512
    cyl_bytes = sec * (meta.get("spt") or 0) * (meta.get("heads") or 0)
    if cyl_bytes > 0 and sec * 2 <= len(buf):
        pt = buf[sec : sec + 16 * 32]
        for i in range(16):
            entry = pt[i * 32 : (i + 1) * 32]
            if len(entry) < 16:
                break
            mid = entry[0]
            if mid == 0:
                continue
            scyl = struct.unpack_from("<H", entry, 10)[0]
            if scyl > 0:
                try_off(scyl * cyl_bytes)
                try_off((scyl * (meta.get("heads") or 1) + entry[9]) * sec * (meta.get("spt") or 1))

    # 3. Fallback: scan first 4 MiB on sector-size boundaries (256B on older PC-98 HDDs).
    if not parts:
        step = sec if sec in (256, 512, 1024) else 512
        limit = min(len(buf), 4 * 1024 * 1024)
        for off in range(0, limit, step):
            try_off(off)
            if len(parts) >= 4:
                break

    return parts


class FatReader:
    def __init__(self, buf: bytes, bpb: dict):
        self.buf = buf
        self.bpb = bpb
        self.fat_bits = bpb["fat_bits"]
        self.fat_off = bpb["fat_off"]
        self.data_off = bpb["data_off"]
        self.cluster_bytes = bpb["cluster_bytes"]
        self.eoc = 0xFF8 if self.fat_bits == 12 else 0xFFF8
        self.bad = 0xFF7 if self.fat_bits == 12 else 0xFFF7

    def next_cluster(self, cl: int) -> int:
        if self.fat_bits == 12:
            idx = self.fat_off + (cl * 3) // 2
            if idx + 2 > len(self.buf):
                return self.eoc
            val = struct.unpack_from("<H", self.buf, idx)[0]
            return (val & 0x0FFF) if (cl % 2 == 0) else (val >> 4)
        idx = self.fat_off + cl * 2
        if idx + 2 > len(self.buf):
            return self.eoc
        return struct.unpack_from("<H", self.buf, idx)[0]

    def read_chain(self, start_cl: int, max_bytes: int | None = None) -> bytes:
        if start_cl < 2:
            return b""
        out = bytearray()
        seen = set()
        cl = start_cl
        while 2 <= cl < self.bad and cl not in seen:
            seen.add(cl)
            off = self.data_off + (cl - 2) * self.cluster_bytes
            if off >= len(self.buf):
                break
            out.extend(self.buf[off : off + self.cluster_bytes])
            if max_bytes is not None and len(out) >= max_bytes:
                break
            nxt = self.next_cluster(cl)
            if nxt >= self.eoc:
                break
            cl = nxt
        return bytes(out[:max_bytes]) if max_bytes is not None else bytes(out)

    @staticmethod
    def decode_name(raw8: bytes, raw3: bytes) -> str:
        # Handle 0x05 -> 0xE5 Shift-JIS lead-byte escaping in DOS 8.3 names.
        if raw8[:1] == b"\x05":
            raw8 = b"\xe5" + raw8[1:]
        name = raw8.rstrip(b" ").decode("cp932", errors="replace")
        ext = raw3.rstrip(b" ").decode("cp932", errors="replace")
        # Sanitize characters unsafe for POSIX paths.
        full = f"{name}.{ext}" if ext else name
        return full.replace("/", "_").replace("\\", "_").replace("\x00", "")

    def iter_dir(self, dir_bytes: bytes, prefix: str = ""):
        for off in range(0, len(dir_bytes) - 31, 32):
            ent = dir_bytes[off : off + 32]
            first = ent[0]
            if first == 0x00:
                break
            if first == 0xE5:
                continue
            attr = ent[11]
            if attr == 0x0F or (attr & 0x08):  # LFN or volume label
                continue
            name = self.decode_name(ent[0:8], ent[8:11])
            if name in (".", "..", ""):
                continue
            start_cl = struct.unpack_from("<H", ent, 26)[0]
            size = struct.unpack_from("<I", ent, 28)[0]
            rel = f"{prefix}/{name}" if prefix else name
            if attr & 0x10:
                yield (rel, True, start_cl, 0)
                if start_cl >= 2:
                    sub = self.read_chain(start_cl)
                    yield from self.iter_dir(sub, rel)
            else:
                yield (rel, False, start_cl, size)

    def walk(self):
        root_bytes = self.buf[
            self.bpb["root_off"] : self.bpb["root_off"] + self.bpb["nroot"] * 32
        ]
        yield from self.iter_dir(root_bytes)


def main():
    ap = argparse.ArgumentParser(description="Inspect and extract PC-98 FAT12/FAT16 disk images (.hdi/.fdi/.hdm)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    for name in ("info", "ls", "extract"):
        p = sub.add_parser(name)
        p.add_argument("image", help="Path to .hdi / .fdi / .hdm / raw image")
        p.add_argument("--partition", type=int, default=0, help="Partition index (default 0)")
        if name == "extract":
            p.add_argument("-o", "--out", required=True, help="Output directory")

    args = ap.parse_args()
    data = open(args.image, "rb").read()
    meta = detect_container(data, args.image)
    buf = data[meta["hdr_size"] :]
    parts = find_partitions(buf, meta)

    if not parts:
        print(f"ERROR: No valid FAT12/FAT16 BPB found in {args.image} (container={meta})", file=sys.stderr)
        return 1

    if args.partition >= len(parts):
        print(f"ERROR: Partition {args.partition} out of range (found {len(parts)})", file=sys.stderr)
        return 1

    bpb = parts[args.partition]
    reader = FatReader(buf, bpb)

    if args.cmd == "info":
        print(f"Container: {meta['kind']} hdr_size=0x{meta['hdr_size']:x} sec_size={meta['sec_size']} "
              f"spt={meta['spt']} heads={meta['heads']} cyls={meta['cyls']}")
        print(f"Partitions found: {len(parts)}")
        for i, p in enumerate(parts):
            abs_off = meta["hdr_size"] + p["part_off"]
            print(f"  [{i}] FAT{p['fat_bits']} part_off=0x{p['part_off']:x} (abs=0x{abs_off:x}) "
                  f"bps={p['bps']} spc={p['spc']} res={p['res']} nfats={p['nfats']} "
                  f"nroot={p['nroot']} spf={p['spf']} clusters={p['num_clusters']} "
                  f"data_abs=0x{meta['hdr_size'] + p['data_off']:x}")
        return 0

    if args.cmd == "ls":
        count = 0
        total_bytes = 0
        exts = collections.Counter()
        for rel, is_dir, start_cl, size in reader.walk():
            if is_dir:
                print(f"[DIR]  {rel}/")
            else:
                print(f"{size:10d}  {rel}")
                count += 1
                total_bytes += size
                exts[os.path.splitext(rel)[1].upper() or "(none)"] += 1
        print(f"---\nFiles: {count}, Total: {total_bytes} bytes")
        print("Extensions:", ", ".join(f"{k}:{v}" for k, v in exts.most_common(20)))
        return 0

    if args.cmd == "extract":
        os.makedirs(args.out, exist_ok=True)
        count = 0
        total_bytes = 0
        exts = collections.Counter()
        for rel, is_dir, start_cl, size in reader.walk():
            dst = os.path.join(args.out, rel)
            if is_dir:
                os.makedirs(dst, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            blob = reader.read_chain(start_cl, size)
            with open(dst, "wb") as f:
                f.write(blob)
            count += 1
            total_bytes += len(blob)
            exts[os.path.splitext(rel)[1].upper() or "(none)"] += 1
        print(f"Extracted {count} files ({total_bytes} bytes) from FAT{bpb['fat_bits']} partition {args.partition} -> {args.out}")
        print("Extensions:", ", ".join(f"{k}:{v}" for k, v in exts.most_common(20)))
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
