"""Integrity data kept in the boot program, outside the movie track."""
import struct
import numpy as np


def checks(data, sector):
    # One value per eight-sector DMA, padded to a fixed stride per bank.
    # The V810 accumulates the same two sums modulo 2^32 in registers.
    assert len(data) % sector == 0 and len(data) <= 0x40000
    result = bytearray()
    for pos in range(0, len(data), 8 * sector):
        words = np.frombuffer(data[pos:pos + 8 * sector], '<u2')
        running = words.cumsum(dtype=np.uint32)
        result += struct.pack('<I', int(running.sum(dtype=np.uint32)))
    return result.ljust(16 * 4, b'\0')


def movie_header(data, sector):
    magic, pictures, chunks, header, rate = struct.unpack_from('<4sIIHH', data)
    if magic != b'RMV2' or rate != 0:
        raise ValueError('Expected RMV2 stereo movie')
    size = 24 + 16 * chunks + 8 * pictures
    result = bytearray(data[:size])
    at = header
    for i in range(chunks):
        start, length = struct.unpack_from('<IH', data, 24 + 16 * i)
        assert start == at
        at += length
        result += checks(data[start * sector:at * sector], sector)
    assert at * sector == len(data), 'Wrong sector size or truncated movie'
    return result
