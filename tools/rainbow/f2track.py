"""Append the movie track as raw 2352-byte sectors. MOVIE_BYTES defaults
to 2324 (XA Form 2). Select 2048 for Mode 1 with EDC and P/Q parity.

    python3 f2track.py DISC.cue DATA [NAME]

The player locates INDEX 01 through the TOC. Include the two-second
pregap in the BIN and account for it in each sector's MSF header.

MOVIE_COPIES (default 2) writes DATA that many times back to back: the
player reads one copy and moves to the next when the disc fails a read
(Rainbow_SetCopy), with no extra seek while both read well.
"""
import os
import sys
from pathlib import Path
import numpy as np

F2 = 2324
GAP = 150
MIN_TRACK = 300


def edc_table():
    t = np.zeros(256, np.uint32)
    for i in range(256):
        e = i
        for _ in range(8):
            e = (e >> 1) ^ (0xD8018001 if e & 1 else 0)
        t[i] = e
    return t


TABLE = edc_table()


def bcd(v):
    return ((v // 10) << 4) | v % 10


def sectors(payload, lba):
    """raw sectors for payload (n x 2324 uint8) starting at lba"""
    n = len(payload)
    raw = np.zeros((n, 2352), np.uint8)
    raw[:, 1:11] = 0xFF
    a = np.arange(n) + lba + 150
    raw[:, 12] = [bcd(int(v)) for v in a // 4500]
    raw[:, 13] = [bcd(int(v)) for v in (a % 4500) // 75]
    raw[:, 14] = [bcd(int(v)) for v in a % 75]
    raw[:, 15] = 2
    raw[:, 18] = raw[:, 22] = 0x28                 # data | Form 2
    raw[:, 24:24 + F2] = payload
    r = np.zeros(n, np.uint32)
    for j in range(16, 2348):                       # every sector at once
        r = (r >> 8) ^ TABLE[(r ^ raw[:, j]) & 0xFF]
    raw[:, 2348:2352] = r.view(np.uint8).reshape(n, 4)
    return raw


def main():
    cue = Path(sys.argv[1])
    source = Path(sys.argv[2])
    size = source.stat().st_size
    block = int(os.getenv('MOVIE_BYTES', '2324'))
    assert block in (2048, F2) and size % block == 0
    mode = 2 if block == F2 else 1
    name = sys.argv[3] if len(sys.argv) > 3 else cue.stem + ('_f2.bin' if mode == 2 else '_m1.bin')
    lines = cue.read_text().rstrip('\n').split('\n')
    if any(name in l for l in lines):
        at = next(i for i, l in enumerate(lines) if name in l)
        lines = lines[:at]
    if any('AUDIO' in l for l in lines[next(i for i, l in enumerate(lines) if 'MODE1' in l):]):
        raise SystemExit('f2track: audio after the data track (set CDDA_DIR empty)')
    lba = 0
    for l in lines:
        if l.startswith('FILE'):
            lba += (cue.parent / l.split('"')[1]).stat().st_size // 2352
    count = size // block
    copies = int(os.getenv('MOVIE_COPIES', '2'))
    assert copies >= 1
    tail = max(GAP, MIN_TRACK - count * copies)
    track = cue.parent / name
    if current(track, source, lba, GAP + count * copies + tail):
        print('f2track: %s unchanged' % name)
    else:
        write(track, source.read_bytes(), lba, mode, block, copies, tail)
    number = 1 + sum(1 for l in lines if l.strip().startswith('TRACK'))
    lines += ['FILE "%s" BINARY' % name, '  TRACK %02d MODE%d/2352' % (number, mode),
              '    INDEX 00 00:00:00', '    INDEX 01 00:02:00']
    cue.write_text('\n'.join(lines) + '\n')
    print('f2track: %s, %d x %d Mode %d sectors at LBA %d' % (name, copies, count, mode, lba + GAP))


def current(track, source, lba, sectors):
    """track was written from source as it is now, at this LBA and length"""
    try:
        st = track.stat()
    except FileNotFoundError:
        return False
    if st.st_size != sectors * 2352 or st.st_mtime < source.stat().st_mtime:
        return False
    with open(track, 'rb') as f:
        head = f.read(16)
    a = lba + 150
    return head[12:15] == bytes((bcd(a // 4500), bcd(a % 4500 // 75), bcd(a % 75)))


def write(track, data, lba, mode, block, copies, tail):
    # Leave a two-second post-gap outside the last still for mastering.
    payload = bytes(GAP * block) + data * copies + bytes(tail * block)
    with open(track, 'wb') as out:
        if mode == 1:
            from pcfx_master import mode1_raw
            out.write(mode1_raw(payload, lba))
        else:
            rows = np.frombuffer(payload, np.uint8).reshape(-1, F2)
            for i in range(0, len(rows), 4096):
                out.write(sectors(rows[i:i + 4096], lba + i).tobytes())


if __name__ == '__main__':
    main()
