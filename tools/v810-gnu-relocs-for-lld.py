#!/usr/bin/env python3
"""Make GNU-assembled V810 objects link correctly with the v810-llvm ld.lld.

GNU as (v810-gcc's binutils) places the relocation of a 16-bit immediate at the
immediate field itself, which in a 32-bit V810 instruction is the second
halfword (instruction + 2).  The LLVM V810 backend places the same relocation
at the start of the instruction, and its ld.lld writes the value to
r_offset + 2.  Linking an unmodified GNU object with ld.lld therefore patches
the halfword after the immediate and corrupts the code.

This tool subtracts 2 from r_offset for the affected types so ld.lld writes
the field GNU as meant.  PC-relative (9/26-bit) and 32-bit relocations use the
same offsets in both tool chains and are left alone.

Usage: v810-gnu-relocs-for-lld.py FILE.a|FILE.o ...   (rewrites in place)

Converted objects are marked in e_ident (byte EI_PAD+6 = 'L') and skipped if
seen again, so running the tool twice is safe.  Converted objects are for
ld.lld only; GNU ld would now mislink them.
"""

import struct
import sys

EM_V810 = 0x24C1  # binutils' EM_CYGNUS_V810 (the machine id used by v810 ELF)
EM_V810_STD = 0x5F  # ELF standard EM_V800 value used by some tools
SHT_RELA = 4
SHT_REL = 9
MARK_INDEX = 15
MARK = ord("L")

# R_V810_16, _8, _HI_S, _HI, _LO, _SDAOFF, _ZDAOFF, _TDAOFF
SHIFTED_TYPES = {3, 4, 5, 7, 8, 9, 10, 11}


def convert_elf(buf: bytearray, base: int, size: int, name: str) -> int:
    if buf[base:base + 4] != b"\x7fELF":
        return 0
    if buf[base + 4] != 1 or buf[base + 5] != 1:
        raise SystemExit(f"{name}: not a 32-bit little-endian ELF object")
    if buf[base + MARK_INDEX] == MARK:
        return 0
    (e_type, e_machine) = struct.unpack_from("<HH", buf, base + 16)
    (e_shoff,) = struct.unpack_from("<I", buf, base + 32)
    (e_shentsize, e_shnum) = struct.unpack_from("<HH", buf, base + 46)
    if e_type != 1:
        raise SystemExit(f"{name}: not a relocatable object (e_type={e_type})")
    changed = 0
    for i in range(e_shnum):
        sh = base + e_shoff + i * e_shentsize
        (sh_type,) = struct.unpack_from("<I", buf, sh + 4)
        if sh_type not in (SHT_RELA, SHT_REL):
            continue
        (sh_offset, sh_size) = struct.unpack_from("<II", buf, sh + 16)
        (sh_entsize,) = struct.unpack_from("<I", buf, sh + 36)
        entsize = sh_entsize or (12 if sh_type == SHT_RELA else 8)
        for off in range(base + sh_offset, base + sh_offset + sh_size, entsize):
            r_offset, r_info = struct.unpack_from("<II", buf, off)
            if (r_info & 0xFF) not in SHIFTED_TYPES:
                continue
            if r_offset < 2:
                raise SystemExit(f"{name}: relocation at offset {r_offset} cannot be shifted")
            struct.pack_into("<I", buf, off, r_offset - 2)
            changed += 1
    buf[base + MARK_INDEX] = MARK
    return changed


def convert_archive(buf: bytearray, path: str) -> int:
    pos = 8
    changed = 0
    while pos + 60 <= len(buf):
        header = bytes(buf[pos:pos + 60])
        if header[58:60] != b"`\n":
            raise SystemExit(f"{path}: bad archive member header at {pos}")
        member = header[:16].decode("ascii", "replace").strip()
        size = int(header[48:58].decode("ascii").strip())
        data = pos + 60
        if member not in ("/", "//", "/SYM64/", "__.SYMDEF", "__.SYMDEF SORTED"):
            changed += convert_elf(buf, data, size, f"{path}({member})")
        pos = data + size + (size & 1)
    return changed


def main(paths):
    if not paths:
        raise SystemExit(__doc__)
    for path in paths:
        with open(path, "rb") as handle:
            buf = bytearray(handle.read())
        if buf[:8] == b"!<arch>\n":
            changed = convert_archive(buf, path)
        else:
            changed = convert_elf(buf, 0, len(buf), path)
        with open(path, "wb") as handle:
            handle.write(buf)
        print(f"relocs  {path}: {changed} immediate relocations moved for ld.lld")


if __name__ == "__main__":
    main(sys.argv[1:])
