#!/usr/bin/env python3
"""Unpack the game's "LZ\\x1A" files (.COM modules, .M/.M2 songs, ...).

  unlz.py in out | unlz.py --dir indir outdir     (--dir: every packed file)

Header: "LZ", 1Ah, unpacked size as 32 bits.  Then LZSS as by Okumura: flag
bytes read from bit 0, 1 = literal, 0 = 12-bit ring position + 4-bit length - 3,
ring of 4096 bytes written from FEEh.
"""
import os
import struct
import sys

MAGIC, HEADER = b'LZ\x1a', 7
RING, START, MIN = 4096, 0xFEE, 3


def packed(data):
    return data[:3] == MAGIC


def unpack(data, fill=0, spare=1):
    """spare: trailing padding bytes allowed after the unpacked stream ends."""
    size, = struct.unpack_from('<I', data, 3)
    ring, at = bytearray([fill]) * RING, START
    out, pos, flags = bytearray(), HEADER, 1
    while len(out) < size:
        if flags == 1:
            flags = data[pos] | 0x100
            pos += 1
        if flags & 1:
            run = data[pos:pos + 1]
            pos += 1
            for b in run:
                out.append(b); ring[at] = b; at = (at + 1) % RING
        else:
            low, high = data[pos], data[pos + 1]
            pos += 2
            src = low | (high & 0xF0) << 4
            for i in range((high & 15) + MIN):
                b = ring[(src + i) % RING]
                out.append(b); ring[at] = b; at = (at + 1) % RING
        flags >>= 1
    if len(out) != size or len(data) - pos > spare:
        raise ValueError('packed data does not end with the file: %d of %d, %d left'
                         % (len(out), size, len(data) - pos))
    return bytes(out)


def main(args):
    if args[0] == '--dir':
        os.makedirs(args[2], exist_ok=True)
        for name in sorted(os.listdir(args[1])):
            path = os.path.join(args[1], name)
            if not os.path.isfile(path):
                continue
            data = open(path, 'rb').read()
            if packed(data):
                open(os.path.join(args[2], name), 'wb').write(unpack(data))
        return
    open(args[1], 'wb').write(unpack(open(args[0], 'rb').read()))


if __name__ == '__main__':
    main(sys.argv[1:])
