#!/usr/bin/env python3
"""Bootstrap a PC-FX port workspace directly from any PC-98 disk image (.hdi/.fdi/.hdm).

Automates the repeatable cold-start steps so neither humans nor AI agents waste turns
re-solving disk geometry, compression, or music scanning:
  1. Creates a PC-FX project via scripts/new-project.sh (unless --no-template).
  2. Extracts the PC-98 disk image via tools/pc98/pc98_disk_extract.py -> work/extracted/.
  3. Unpacks any "LZ\\x1A" (Okumura LZSS) or EXEPACKed .EXE files -> work/unpacked/.
  4. Scans for MIDI/S98/VGM/PMD cues via tools/pc98/pc98_music_scan.py and carves any
     embedded Standard MIDI Files -> work/midi/.
  5. Writes PC98_REPORT.json and PC98_REPORT.md with exact next steps for PC-FX.

No game-specific offsets, filenames, or assumptions.
"""

import argparse
import collections
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLKIT_ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)

import exepack  # noqa: E402
import pc98_disk_extract as disk  # noqa: E402
import pc98_music_scan as mscan  # noqa: E402
import pc98_probe  # noqa: E402
import unlz  # noqa: E402


def is_exepack(data: bytes) -> bool:
    return b"Packed file is corrupt" in data and len(data) >= 32 and data[:2] in (b"MZ", b"ZM")


def run_bootstrap(image_path: str, dest: str, name: str, no_template: bool, trace_x86: bool, template: str = "pc98-480i") -> int:
    image_path = os.path.abspath(image_path)
    dest = os.path.abspath(dest)
    if not os.path.isfile(image_path):
        print(f"ERROR: image not found: {image_path}", file=sys.stderr)
        return 1

    if not no_template and not os.path.exists(os.path.join(dest, "Makefile")):
        new_proj = os.path.join(TOOLKIT_ROOT, "scripts", "new-project.sh")
        if os.path.isfile(new_proj):
            subprocess.run([new_proj, "--template", template, name, dest], check=True)
    os.makedirs(dest, exist_ok=True)
    for sub in ("work/extracted", "work/unpacked", "work/midi", "art/png", "art/epx", "work/music"):
        os.makedirs(os.path.join(dest, sub), exist_ok=True)

    # 1. Extract disk image
    data = open(image_path, "rb").read()
    meta = disk.detect_container(data, image_path)
    buf = data[meta["hdr_size"] :]
    parts = disk.find_partitions(buf, meta)
    if not parts:
        print(f"ERROR: no valid FAT12/FAT16 partition found in {image_path}", file=sys.stderr)
        return 1
    bpb = parts[0]
    reader = disk.FatReader(buf, bpb)

    ext_root = os.path.join(dest, "work", "extracted")
    extracted = []
    exts = collections.Counter()
    for rel, is_dir, start_cl, size in reader.walk():
        dst = os.path.join(ext_root, rel)
        if is_dir:
            os.makedirs(dst, exist_ok=True)
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        blob = reader.read_chain(start_cl, size)
        with open(dst, "wb") as f:
            f.write(blob)
        extracted.append((rel, len(blob), dst))
        exts[os.path.splitext(rel)[1].upper() or "(none)"] += 1

    # 2. Unpack generic LZSS / EXEPACK files + scan music headers
    unpacked = []
    music_hits = []
    midi_extracted = []
    exes = []
    archive_candidates = []

    for rel, size, full in extracted:
        low = rel.lower()
        ext = os.path.splitext(low)[1]
        if size > 50_000 and ext in (".pck", ".pak", ".dat", ".arc", ".bin", ".hdf", ".ldf", ".gpb"):
            archive_candidates.append({"path": rel, "size": size})
        if ext in (".exe", ".com") and os.path.basename(low) not in ("command.com",):
            exes.append({"path": rel, "size": size})

        blob = open(full, "rb").read()
        if unlz.packed(blob):
            try:
                raw = unlz.unpack(blob)
                out_p = os.path.join(dest, "work", "unpacked", rel)
                os.makedirs(os.path.dirname(out_p), exist_ok=True)
                with open(out_p, "wb") as f:
                    f.write(raw)
                unpacked.append({"path": rel, "kind": "LZ1A", "packed": size, "unpacked": len(raw)})
            except Exception as e:
                unpacked.append({"path": rel, "kind": "LZ1A_ERR", "error": str(e)})
        elif is_exepack(blob):
            try:
                prog = exepack.load(full)
                out_p = os.path.join(dest, "work", "unpacked", rel + ".bin")
                os.makedirs(os.path.dirname(out_p), exist_ok=True)
                with open(out_p, "wb") as f:
                    f.write(prog.image)
                unpacked.append({
                    "path": rel,
                    "kind": "EXEPACK",
                    "packed": size,
                    "unpacked": len(prog.image),
                    "entry": f"{prog.cs:04x}:{prog.ip:04x}",
                    "relocs": len(prog.relocs),
                })
            except Exception as e:
                unpacked.append({"path": rel, "kind": "EXEPACK_ERR", "error": str(e)})

        if ext in mscan.MUSIC_EXTS:
            music_hits.append({"path": rel, "kind": "EXT", "size": size})
        for kind, off, length, detail in mscan.scan_embedded_headers(blob)[:8]:
            music_hits.append({"path": rel, "kind": kind, "offset": f"0x{off:x}", "length": length, "detail": detail})
            if kind == "MIDI" and length > 0:
                safe = rel.replace("/", "_").replace(".", "_")
                mid_p = os.path.join(dest, "work", "midi", f"{safe}_0x{off:x}.mid")
                with open(mid_p, "wb") as f:
                    f.write(blob[off : off + length])
                midi_extracted.append({"src": rel, "out": os.path.relpath(mid_p, dest), "bytes": length})

    # 3. Auto-probe largest archive candidates so transform/directory hints land in PC98_REPORT.md
    archive_probes = {}
    sorted_archives = sorted(archive_candidates, key=lambda x: -x["size"])[:15]
    for a in sorted_archives:
        full_p = os.path.join(ext_root, a["path"])
        try:
            archive_probes[a["path"]] = pc98_probe.probe_file(full_p)
        except Exception as e:
            archive_probes[a["path"]] = {"error": str(e)}

    # 4. Optional Capstone x86-16 trace of unpacked/standalone EXEs
    x86_traces = []
    if trace_x86:
        try:
            sys.path.insert(0, os.path.join(HERE, "recomp"))
            import disasm_16
            for u in unpacked:
                if u["kind"] == "EXEPACK":
                    bin_p = os.path.join(dest, "work", "unpacked", u["path"] + ".bin")
                    cs, ip = (int(x, 16) for x in u["entry"].split(":"))
                    entry = cs * 16 + ip
                    rep = disasm_16.trace_16(open(bin_p, "rb").read(), [entry], base=0)
                    x86_traces.append({
                        "path": u["path"],
                        "entry": f"0x{entry:x}",
                        "functions": rep["functions_found"],
                        "ints": list(rep["interrupts"].keys()),
                        "ports": list(rep["io_ports"].keys())[:16],
                    })
        except Exception as e:
            x86_traces.append({"error": str(e)})

    report = {
        "source_image": image_path,
        "container": meta,
        "partition": {k: (hex(v) if k.endswith("_off") else v) for k, v in bpb.items()},
        "files_extracted": len(extracted),
        "total_bytes": sum(sz for _, sz, _ in extracted),
        "extensions": dict(exts.most_common(30)),
        "executables": sorted(exes, key=lambda x: -x["size"]),
        "archive_candidates": sorted(archive_candidates, key=lambda x: -x["size"])[:25],
        "archive_probes": archive_probes,
        "unpacked": unpacked,
        "music_hits": music_hits[:50],
        "midi_extracted": midi_extracted,
        "x86_traces": x86_traces,
    }

    with open(os.path.join(dest, "PC98_REPORT.json"), "w") as f:
        json.dump(report, f, indent=2)

    lines = [
        f"# PC-98 Bootstrap Report — `{os.path.basename(image_path)}`",
        "",
        f"- **Container**: `{meta['kind']}` (`hdr_size=0x{meta['hdr_size']:x}`, `sec_size={meta['sec_size']}`, `{meta['cyls']}×{meta['heads']}×{meta['spt']}`)",
        f"- **Partition**: `FAT{bpb['fat_bits']}` at `part_off=0x{bpb['part_off']:x}` (`data_abs=0x{meta['hdr_size']+bpb['data_off']:x}`, `bps={bpb['bps']}`, `spc={bpb['spc']}`)",
        f"- **Extracted**: **{len(extracted)} files** (`{report['total_bytes']:,}` bytes) into `work/extracted/`",
        f"- **Extensions**: {', '.join(f'`{k}:{v}`' for k, v in exts.most_common(15))}",
        f"- **Unpacked (LZ1A / EXEPACK)**: {len(unpacked)}",
        f"- **Music cues**: {len(music_hits)} ({len(midi_extracted)} embedded MIDIs carved into `work/midi/`)",
        "",
        "## Executables",
    ]
    for e in report["executables"][:15]:
        lines.append(f"- `{e['path']}` ({e['size']:,} B)")
    if report["archive_candidates"]:
        lines.append("\n## Large Data / Archive Candidates")
        for a in report["archive_candidates"][:15]:
            pr = archive_probes.get(a["path"])
            if pr and "error" not in pr:
                comp = " `[COMPRESSED?]`" if pr.get("likely_compressed") else ""
                lines.append(f"- `{a['path']}` ({a['size']:,} B, H={pr['entropy_head64k']}{comp})")
                obf = pr.get("obfuscation_hint")
                if obf:
                    lines.append(
                        f"  - `obf?`: `{obf['transform']}` reveals {obf['filename_hits']} filenames: "
                        + ", ".join(f"`{s}`" for s in obf["sample"][:6])
                        + f" | head: `|{obf['head32_ascii']}|`"
                    )
                    oft = obf.get("filename_table")
                    if oft:
                        lines.append(
                            f"  - `dir?`: stride={oft['stride']} B @ {oft['first_name_offset']} "
                            f"({oft['count_detected']}+ entries)"
                        )
                elif pr.get("filename_table"):
                    ft = pr["filename_table"]
                    lines.append(
                        f"  - `dir?`: stride={ft['stride']} B @ {ft['first_name_offset']} "
                        f"({ft['count_detected']}+ entries): {', '.join(ft['sample'][:4])}"
                    )
                for ot in pr.get("offset_tables", [])[:2]:
                    lines.append(
                        f"  - `tbl?`: u{ot['width']} ~{ot['estimated_entries']} entries: "
                        + ", ".join(ot["first_offsets"][:6])
                    )
                for s in pr.get("signatures", [])[:3]:
                    lines.append(f"  - `sig`: {s['label']} @ {s['offset']}")
            else:
                lines.append(f"- `{a['path']}` ({a['size']:,} B)")
    if unpacked:
        lines.append("\n## Unpacked Files (`work/unpacked/`)")
        for u in unpacked[:20]:
            lines.append(f"- `{u['path']}` — `{u['kind']}`")
    if music_hits:
        lines.append("\n## Music Cues")
        for m in music_hits[:20]:
            lines.append(f"- `{m['path']}` — `{m['kind']}` {m.get('offset','')} {m.get('detail','')}")
    lines.extend([
        "",
        "## Recommended Next Steps",
        "1. Read `PCFX_Skills/pcfx-port-pc98/SKILL.md` (and `pcfx-mixed-mode-graphics` + `pcfx-king-framebuffer` for 1024-tick/480i).",
        "2. Inspect large archives/graphics in `work/extracted/` and decode real preview PNGs into `art/png/`, then run `python3 tools/pc98/pc98_gfx_tool.py scale2x art/png art/epx`.",
        "3. Render BGM (via `vendor/pc98hle_emu` or `pmdwin`/`fmplayer`/`fluidsynth`) to WAV, trim with `tools/pc98/trim_wav.py`, and convert via `tools/audio/chiptune_convert.py`.",
        "4. Use `tools/pc98/recomp/disasm_16.py` + `flow.py` to map game entry points, `INT` calls, and PC-98 I/O ports.",
        "5. Build and test the PC-FX vertical slice with `make cd` and `pcfx-headless`.",
        "",
    ])
    with open(os.path.join(dest, "PC98_REPORT.md"), "w") as f:
        f.write("\n".join(lines))

    checklist = [
        "# PC-98 -> PC-FX Port Checklist",
        "",
        "Run these gates in order (do not skip ahead to placeholder art):",
        "",
        f"- [ ] 1. **Probe unknown archives**: `python3 {TOOLKIT_ROOT}/tools/pc98/pc98_probe.py work/extracted/`",
        f"- [ ] 2. **Identify raw planar layout** (if uncompressed): `python3 {TOOLKIT_ROOT}/tools/pc98/pc98_gfx_sweep.py <raw> work/sweep.png`",
        "- [ ] 3. **Decode >= 1 real game PNG** into `art/png/` (no solid-color placeholders).",
        f"- [ ] 4. **Upscale (optional EPX/Scale2X)**: `python3 {TOOLKIT_ROOT}/tools/pc98/pc98_gfx_tool.py scale2x art/png art/epx`",
        f"- [ ] 5. **Pack 480i asset blob**: `python3 {TOOLKIT_ROOT}/tools/pc98/pc98_pack_assets.py <png> build`",
        f"- [ ] 6. **Lint C code & PNGs**: `python3 {TOOLKIT_ROOT}/tools/pc98/pcfx_lint.py .`",
        "- [ ] 7. **Build bootable disc**: `make cd` (produces `.cue`/`.bin`).",
        "- [ ] 8. **Verify in emulator**: `./scripts/run-headless.sh --pcfx --frames 1800 --screenshot build/shot.png <game.cue>`",
        "",
    ]
    with open(os.path.join(dest, "CHECKLIST.md"), "w") as f:
        f.write("\n".join(checklist))

    print(f"Bootstrapped {dest}")
    print(f"  Extracted: {len(extracted)} files ({report['total_bytes']:,} B) | Unpacked: {len(unpacked)} | Music hits: {len(music_hits)} | MIDIs carved: {len(midi_extracted)}")
    print(f"  Report: {os.path.join(dest, 'PC98_REPORT.md')}")
    print(f"  Checklist: {os.path.join(dest, 'CHECKLIST.md')}")
    return 0


def main():
    ap = argparse.ArgumentParser(description="Bootstrap a PC-FX port workspace from any PC-98 .hdi/.fdi/.hdm image")
    ap.add_argument("image", help="Path to PC-98 .hdi / .fdi / .hdm / raw disk image")
    ap.add_argument("dest", help="Target project directory to create/populate")
    ap.add_argument("--name", default="pc98_port", help="PC-FX project name (default: pc98_port)")
    ap.add_argument("--template", default="pc98-480i", choices=("hello", "pc98-480i"),
                    help="Project template (default: pc98-480i)")
    ap.add_argument("--no-template", action="store_true", help="Skip scripts/new-project.sh template creation")
    ap.add_argument("--trace-x86", action="store_true", help="Run Capstone 16-bit trace on unpacked EXEPACKed EXEs")
    args = ap.parse_args()
    return run_bootstrap(args.image, args.dest, args.name, args.no_template, args.trace_x86, args.template)


if __name__ == "__main__":
    raise SystemExit(main())
