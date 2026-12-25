#!/usr/bin/env python3
"""Unpack an EXEPACKed program: exepack.py IN.EXE OUT.bin   (the image as loaded at segment 0; prints its start)

`load()` also gives the relocations, as offsets of words that hold a segment.
"""
import struct
import sys
from collections import namedtuple

Program = namedtuple('Program', 'image ip cs sp ss relocs')
MESSAGE = b'Packed file is corrupt'


def load(path):
    exe = open(path, 'rb').read()
    head = struct.unpack_from('<14H', exe)
    body, at = exe[head[4] * 16:], head[11] * 16
    ip, cs, _, size, sp, ss, length, skip, mark = struct.unpack_from('<9H', body, at)
    assert mark == 0x4252, 'not EXEPACK'
    out = bytearray(length * 16)
    src, dst = at - (skip - 1) * 16, length * 16
    while body[src - 1] == 0xFF:
        src -= 1
    while True:                                                        # from the end to the start
        code, count = body[src - 1], struct.unpack_from('<H', body, src - 3)[0]
        src -= 3
        assert dst >= count
        if code & 0xFE == 0xB0:
            src -= 1
            out[dst - count:dst] = bytes([body[src]]) * count
        else:
            assert code & 0xFE == 0xB2, hex(code)
            src -= count
            out[dst - count:dst] = body[src:src + count]
        dst -= count
        if code & 1:
            break
    out[:dst] = body[:dst]
    assert src == dst or dst <= src
    p, relocs = body.index(MESSAGE, at) + len(MESSAGE), []
    for part in range(16):
        n, = struct.unpack_from('<H', body, p)
        relocs += [part * 0x10000 + v for v in struct.unpack_from('<%dH' % n, body, p + 2)]
        p += 2 + 2 * n
    assert p <= at + size
    return Program(bytes(out), ip, cs, sp, ss, relocs)


if __name__ == '__main__':
    p = load(sys.argv[1])
    open(sys.argv[2], 'wb').write(p.image)
    print('%d bytes, start %04x:%04x, stack %04x:%04x, %d relocations' % (len(p.image), p.cs, p.ip, p.ss, p.sp, len(p.relocs)))
