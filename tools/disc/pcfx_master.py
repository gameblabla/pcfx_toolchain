#!/usr/bin/env python3
"""pcfx_master.py - lay a PC-FX disc image out for pressing (Red Book / Yellow Book), check one,
and make a DDP 2.00 fileset of it.

    pcfx_master.py check  DISC.cue
    pcfx_master.py master DISC.cue OUTDIR [--name NAME] [--cooked] [--ddp DDPDIR] [--openddp PATH]
                                         [--relocate-test]

`master` reads the cue sheet pcfx-cdlink wrote (any CDRWin cue sheet of BINARY files) and writes
OUTDIR/NAME.cue with one .bin per track, applying the rules below. It never moves a data sector
of a data track relative to the track's own start, and never moves the first data track: the
LBAs a program was linked with stay right. Only tracks BEHIND the data move (CD-DA, found by
track number through the TOC: pcfx-cdlink's cddaheader names track numbers, not LBAs).

Rules (FE_game pcfx/tools/mkdisc.py, docs/PCFX-PORT.md "Finding the data, and its copy"; the DDP
work in ~/Documents/DEV/DDP: openddp README, the plant reports in CD.txt):

  1. A data track behind a track of another mode starts with a 2 s pre-gap (INDEX 00, 150 empty
     sectors of its own mode). Missing in front of the FIRST data track it cannot be added here
     (that would move the linked LBAs): link the disc with it (TRACK1_WAV in scripts/pcfx-rules.mk,
     pcfx-cdlink `track1audio`). Missing elsewhere: an error.
  2. An audio track behind a data track starts with a 2 s pre-gap (silence): added when missing.
  3. The last data track in front of audio, or at the end of the disc, ends with a 2 s post-gap:
     150 empty sectors inside the track. A plant has zeroed the last 150 sectors of a data track,
     taking them for the post-gap without looking (a Dreamcast pressing, CD.txt): they must hold
     nothing. Empty sectors already there count; the rest are appended.
  4. Every track is at least 4 s (300 sectors) from its INDEX 01: padded at its end.
  5. No CATALOG of zeros (an all-zero UPC/EAN is dropped).
  6. Mode 1 data tracks become MODE1/2352: raw sectors with sync, header, EDC and P/Q parity, as on
     retail PC-FX discs (--cooked keeps MODE1/2048). openddp stores Mode 1 as 2048-byte user data
     either way (the plant re-encodes it).
  7. Warnings: Mode 2 Form 1 tracks (HOFA's premastering does not take CD-XA Form 1, CD.txt),
     a disc over 74 minutes (79:59 is the absolute limit).

The program must still find its data the way the BIOS finds the boot track: by the drive's TOC
first, the linked LBA only as a fallback (PCFX_Skills/pcfx-cd-assets "Discs for pressing";
examples/rainbow-movie/src/rainbow_disc.c). A plant may lay the disc out differently from any cue.

--relocate-test puts a 4 s silent audio track 1 and a 2 s pre-gap in front of the first data track,
moving every data LBA by 450 sectors, as a plant's different layout would. Only for testing that a
program finds its data through the TOC; never for a release.

--ddp runs openddp (env OPENDDP, toolchain/bin, or PATH next to the toolkit):
`openddp --no-postgap -c -m NAME OUTDIR/NAME.cue DDPDIR` (the post-gap is already in the image),
then `openddp -i -y DDPDIR` to verify it.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np

GAP = 150                # 2 s
MIN_TRACK = 300          # 4 s
DISC_WARN = 74 * 60 * 75
DISC_MAX = 79 * 60 * 75 + 59 * 75 + 74

SECTOR_BYTES = {'AUDIO': 2352, 'MODE1/2048': 2048, 'MODE1/2352': 2352, 'MODE2/2352': 2352,
                'MODE2/2336': 2336, 'MODE2/2048': 2048}


# ------------------------------------------------------------------------- raw Mode 1 sectors
# (FE_game pcfx/tools/mkdisc.py: checked byte for byte against a retail PC-FX data track)

def _tables():
    f = np.zeros(256, np.uint8)
    b = np.zeros(256, np.uint8)
    for i in range(256):
        j = ((i << 1) ^ (0x11D if i & 0x80 else 0)) & 255
        f[i] = j
        b[i ^ j] = i
    e = np.zeros(256, np.uint32)
    for i in range(256):
        r = i
        for _ in range(8):
            r = (r >> 1) ^ (0xD8018001 if r & 1 else 0)
        e[i] = r
    return f, b, e


ECC_F, ECC_B, EDC_T = _tables()


def _ecc_index(major_count, minor_count, major_mult, minor_inc):
    size = major_count * minor_count
    idx = np.zeros((major_count, minor_count), np.int64)
    for major in range(major_count):
        k = (major >> 1) * major_mult + (major & 1)
        for minor in range(minor_count):
            idx[major, minor] = k
            k += minor_inc
            if k >= size:
                k -= size
    return idx


P_INDEX = _ecc_index(86, 24, 2, 86)
Q_INDEX = _ecc_index(52, 43, 86, 88)


def _ecc(src, idx):
    g = src[:, idx]
    a = np.zeros(g.shape[:2], np.uint8)
    b = a.copy()
    for m in range(g.shape[2]):
        t = g[:, :, m]
        a = ECC_F[a ^ t]
        b ^= t
    a = ECC_B[ECC_F[a] ^ b]
    return np.concatenate([a, a ^ b], axis=1)


def mode1_raw(data, lba0):
    """2048-byte sectors -> raw MODE 1 sectors (sync, header, data, EDC, zeros, P and Q) at LBAs lba0.."""
    n = len(data) // 2048
    out = []
    for start in range(0, n, 4096):                       # in pieces: memory stays bounded
        m = min(4096, n - start)
        s = np.zeros((m, 2352), np.uint8)
        s[:, 1:11] = 0xFF
        a = np.arange(m) + lba0 + start + 150
        mins, left = a // 4500, a % 4500
        secs, frames = left // 75, left % 75
        bcd = lambda v: ((v // 10) << 4) | (v % 10)
        s[:, 12] = bcd(mins)
        s[:, 13] = bcd(secs)
        s[:, 14] = bcd(frames)
        s[:, 15] = 1
        s[:, 16:2064] = np.frombuffer(data, np.uint8, m * 2048, start * 2048).reshape(m, 2048)
        r = np.zeros(m, np.uint32)
        for i in range(2064):
            r = (r >> 8) ^ EDC_T[(r ^ s[:, i]) & 255]
        s[:, 2064:2068] = r.astype('<u4').view(np.uint8).reshape(m, 4)
        s[:, 0x81C:0x8C8] = _ecc(s[:, 0xC:], P_INDEX)
        s[:, 0x8C8:0x930] = _ecc(s[:, 0xC:], Q_INDEX)
        out.append(s.tobytes())
    return b''.join(out)


# ------------------------------------------------------------------------------- cue sheet

class Track:
    def __init__(self, number, mode):
        self.number = number
        self.mode = mode
        self.file = None
        self.indexes = {}          # index -> sector offset in its file
        self.pregap_lines = 0      # PREGAP (not in the file)
        self.postgap_lines = 0     # POSTGAP (not in the file)
        self.flags = None
        self.end = None            # sector offset in its file where the track ends

    @property
    def is_data(self):
        return self.mode != 'AUDIO'

    @property
    def sector_bytes(self):
        return SECTOR_BYTES[self.mode]


def msf_to_sectors(text):
    m, s, f = (int(v) for v in text.split(':'))
    return (m * 60 + s) * 75 + f


def parse_cue(path):
    path = Path(path)
    tracks, catalog, current_file = [], None, None
    for raw in path.read_text(errors='replace').splitlines():
        line = raw.strip()
        if not line or line.upper().startswith('REM'):
            continue
        word = line.split()[0].upper()
        if word == 'FILE':
            m = re.match(r'FILE\s+"(.*)"\s+(\S+)', line, re.I) or re.match(r'FILE\s+(\S+)\s+(\S+)', line, re.I)
            if not m or m.group(2).upper() != 'BINARY':
                raise SystemExit('pcfx_master: only BINARY files are supported: %s' % line)
            current_file = (path.parent / m.group(1)).resolve()
        elif word == 'TRACK':
            _, number, mode = line.split()[:3]
            mode = mode.upper()
            if mode not in SECTOR_BYTES:
                raise SystemExit('pcfx_master: track mode %s not supported' % mode)
            t = Track(int(number), mode)
            t.file = current_file
            tracks.append(t)
        elif word == 'INDEX':
            _, index, msf = line.split()[:3]
            tracks[-1].indexes[int(index)] = msf_to_sectors(msf)
        elif word == 'PREGAP':
            tracks[-1].pregap_lines = msf_to_sectors(line.split()[1])
        elif word == 'POSTGAP':
            tracks[-1].postgap_lines = msf_to_sectors(line.split()[1])
        elif word == 'FLAGS':
            tracks[-1].flags = ' '.join(line.split()[1:])
        elif word == 'CATALOG':
            catalog = line.split()[1]
    if not tracks:
        raise SystemExit('pcfx_master: no tracks in %s' % path)
    # where each track ends inside its file: the next track's first index in the same file, or the file's end
    for i, t in enumerate(tracks):
        nxt = tracks[i + 1] if i + 1 < len(tracks) else None
        if nxt is not None and nxt.file == t.file:
            t.end = min(nxt.indexes.values())
        else:
            size = t.file.stat().st_size
            if size % t.sector_bytes:
                raise SystemExit('pcfx_master: %s is not a whole number of %d-byte sectors' % (t.file, t.sector_bytes))
            t.end = size // t.sector_bytes
        if 1 not in t.indexes:
            raise SystemExit('pcfx_master: track %d has no INDEX 01' % t.number)
    return tracks, catalog


def read_sectors(t, first, count):
    with open(t.file, 'rb') as f:
        f.seek(first * t.sector_bytes)
        return f.read(count * t.sector_bytes)


def user_data(t, raw):
    """a Mode 1 track's sectors as 2048-byte user data"""
    if t.mode == 'MODE1/2048':
        return raw
    if t.mode == 'MODE1/2352':
        a = np.frombuffer(raw, np.uint8).reshape(-1, 2352)
        return a[:, 16:2064].tobytes()
    raise ValueError(t.mode)


def layout(tracks):
    """[(track, pregap sectors, body sectors)] as the cue gives them; pregap counts INDEX 00 and PREGAP"""
    out = []
    for t in tracks:
        start = min(t.indexes.values())
        pregap = t.indexes[1] - start + t.pregap_lines
        body = t.end - t.indexes[1]
        out.append((t, pregap, body))
    return out


def trailing_empty(t, body):
    """how many sectors at the end of a data track's body are empty (all-zero user data)"""
    if not t.mode.startswith('MODE1'):
        return 0
    count = 0
    chunk = 64
    end = t.indexes[1] + body
    while count < body:
        n = min(chunk, body - count)
        data = user_data(t, read_sectors(t, end - count - n, n))
        a = np.frombuffer(data, np.uint8).reshape(n, 2048)
        empty = ~a.any(axis=1)
        k = 0
        while k < n and empty[n - 1 - k]:
            k += 1
        count += k
        if k < n or count >= GAP:
            break
    return count


# ---------------------------------------------------------------------------------- check

def check(tracks, catalog, quiet=False):
    """problems found: (level, text) with level 'error' | 'fix' | 'warn'"""
    problems = []
    rows = layout(tracks)
    lba = 0
    for i, (t, pregap, body) in enumerate(rows):
        prev = rows[i - 1][0] if i else None
        nxt = rows[i + 1][0] if i + 1 < len(rows) else None
        if prev is not None:
            lba += pregap
        start = lba
        if t.is_data and prev is not None and prev.mode != t.mode and pregap < GAP:
            first_data = not any(r[0].is_data for r in rows[:i])
            problems.append(('error', 'track %d (%s) behind a %s track has a %d-sector pre-gap, needs %d%s'
                             % (t.number, t.mode, prev.mode, pregap, GAP,
                                ': link the disc with it (TRACK1_WAV / pcfx-cdlink track1audio)' if first_data else '')))
        if not t.is_data and prev is not None and prev.is_data and pregap < GAP:
            problems.append(('fix', 'audio track %d behind data has a %d-sector pre-gap: %d added' % (t.number, pregap, GAP - pregap)))
        if t.is_data and (nxt is None or not nxt.is_data):
            empty = trailing_empty(t, body)
            if empty < GAP:
                problems.append(('fix', 'data track %d ends with %d empty sectors: %d appended as its post-gap' % (t.number, empty, GAP - empty)))
        if body < MIN_TRACK:
            problems.append(('fix', 'track %d is %d sectors: padded to %d (4 s)' % (t.number, body, MIN_TRACK)))
        if t.mode in ('MODE2/2048',):
            problems.append(('warn', 'track %d is Mode 2 Form 1: HOFA premastering does not take CD-XA Form 1 (CD.txt)' % t.number))
        if t.pregap_lines or t.postgap_lines:
            problems.append(('fix', 'track %d has PREGAP/POSTGAP lines: written into the image' % t.number))
        if not quiet:
            print('  track %02d %-10s LBA %6d  pre-gap %3d  %6d sectors' % (t.number, t.mode, start, pregap, body))
        lba += body
    if catalog is not None and set(catalog) <= {'0'}:
        problems.append(('fix', 'CATALOG of zeros: dropped'))
    if lba > DISC_MAX:
        problems.append(('error', 'disc is %d sectors, over 79:59:74' % lba))
    elif lba > DISC_WARN:
        problems.append(('warn', 'disc is %d sectors, over 74 minutes: not every player reads that far' % lba))
    if not quiet:
        print('  %d sectors (%d:%02d)' % (lba, lba // 4500, lba // 75 % 60))
    return problems


# --------------------------------------------------------------------------------- master

def master(tracks, catalog, out_dir, name, cooked, relocate_test):
    out_dir.mkdir(parents=True, exist_ok=True)
    rows = layout(tracks)
    cue = []
    report = []
    lba = 0
    number = 1

    if relocate_test:
        silence = bytes(MIN_TRACK * 2352)
        fn = '%s_t%02d.bin' % (name, number)
        (out_dir / fn).write_bytes(silence)
        cue += ['FILE "%s" BINARY' % fn, '  TRACK %02d AUDIO' % number, '    INDEX 01 00:00:00']
        report.append('track %02d AUDIO      (relocate test) %d sectors at LBA 0' % (number, MIN_TRACK))
        lba += MIN_TRACK
        number += 1

    for i, (t, pregap, body) in enumerate(rows):
        prev = rows[i - 1][0] if i else None
        nxt = rows[i + 1][0] if i + 1 < len(rows) else None
        if relocate_test and i == 0:
            prev_mode = 'AUDIO'
        else:
            prev_mode = prev.mode if prev is not None else None

        # pre-gap
        if prev_mode is None:
            new_pregap = pregap                                   # the disc's first track: as given (its 2 s are the lead-in's)
        elif t.is_data and prev_mode != t.mode:
            new_pregap = max(pregap, GAP)
            if pregap < GAP and not (relocate_test and i == 0):
                raise SystemExit('pcfx_master: track %d needs a 2 s pre-gap the program was not linked with; '
                                 'link it in (TRACK1_WAV / pcfx-cdlink track1audio)' % t.number)
        elif not t.is_data and prev is not None and prev.is_data:
            new_pregap = max(pregap, GAP)
        else:
            new_pregap = pregap

        # body: the sectors as given, then the post-gap and the 4 s minimum
        tail = 0
        if t.is_data and (nxt is None or not nxt.is_data):
            tail = max(0, GAP - trailing_empty(t, body))
        tail = max(tail, MIN_TRACK - body)

        start_in_file = min(t.indexes.values())
        given_pregap_in_file = t.indexes[1] - start_in_file
        fn = '%s_t%02d.bin' % (name, number)
        index01 = lba + new_pregap
        if t.mode.startswith('MODE1'):
            mode = 'MODE1/2048' if cooked else 'MODE1/2352'
        else:
            mode = t.mode
        with open(out_dir / fn, 'wb') as f:
            if t.mode.startswith('MODE1'):
                before = new_pregap - given_pregap_in_file
                count = given_pregap_in_file + body
                for pos in range(0, before + count + tail, 4096):
                    end = min(pos + 4096, before + count + tail)
                    first = max(0, pos - before)
                    size = max(0, min(count, end - before) - first)
                    data = bytes(max(0, min(end, before) - pos) * 2048)
                    if size:
                        data += user_data(t, read_sectors(t, start_in_file + first, size))
                    data = data.ljust((end - pos) * 2048, b'\0')
                    f.write(data if cooked else mode1_raw(data, lba + pos))
            else:
                if t.mode != 'AUDIO':
                    raise SystemExit('pcfx_master: track %d %s: only Mode 1 data tracks are re-laid; '
                                     'build Mode 2 tracks with their gaps (FE_game mkdisc.py)' % (t.number, t.mode))
                f.write(bytes((new_pregap - given_pregap_in_file) * 2352))
                f.write(read_sectors(t, start_in_file, given_pregap_in_file + body))
                f.write(bytes(tail * 2352))
        cue.append('FILE "%s" BINARY' % fn)
        cue.append('  TRACK %02d %s' % (number, mode))
        if t.flags:
            cue.append('    FLAGS %s' % t.flags)
        if new_pregap:
            cue.append('    INDEX 00 00:00:00')
            cue.append('    INDEX 01 %02d:%02d:%02d' % (new_pregap // 4500, new_pregap // 75 % 60, new_pregap % 75))
        else:
            cue.append('    INDEX 01 00:00:00')
        report.append('track %02d %-10s LBA %6d (was %s)  pre-gap %3d  %6d + %d sectors'
                      % (number, mode, index01, 'track %d' % t.number, new_pregap, body, tail))
        lba = index01 + body + tail
        number += 1

    if catalog is not None and not set(catalog) <= {'0'}:
        cue.insert(0, 'CATALOG %s' % catalog)
    (out_dir / (name + '.cue')).write_text('\n'.join(cue) + '\n')
    for line in report:
        print('  ' + line)
    print('  %d sectors (%d:%02d): %s' % (lba, lba // 4500, lba // 75 % 60, out_dir / (name + '.cue')))
    return out_dir / (name + '.cue')


def find_openddp(explicit):
    for candidate in (explicit, os.environ.get('OPENDDP'),
                      str(Path(__file__).resolve().parents[2] / 'toolchain' / 'bin' / 'openddp'),
                      shutil.which('openddp')):
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return candidate
    return None


def make_ddp(cue, ddp_dir, name, openddp):
    tool = find_openddp(openddp)
    if not tool:
        raise SystemExit('pcfx_master: openddp not found (--openddp, OPENDDP, toolchain/bin, or PATH)')
    if ddp_dir.exists():
        shutil.rmtree(ddp_dir)
    ddp_dir.mkdir(parents=True)
    sys.stdout.flush()
    subprocess.run([tool, '--no-postgap', '-c', '-m', name[:48], str(cue), str(ddp_dir)], check=True)
    subprocess.run([tool, '-i', '-y', str(ddp_dir)], check=True)


def main():
    sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='command', required=True)
    c = sub.add_parser('check', help='report the layout and what master would change')
    c.add_argument('cue')
    m = sub.add_parser('master', help='write the pressing layout')
    m.add_argument('cue')
    m.add_argument('out')
    m.add_argument('--name', help='output name (default: the cue sheet\'s)')
    m.add_argument('--cooked', action='store_true', help='keep Mode 1 tracks as 2048-byte sectors')
    m.add_argument('--ddp', help='also write a DDP 2.00 fileset into this directory (openddp)')
    m.add_argument('--openddp', help='openddp executable')
    m.add_argument('--relocate-test', action='store_true',
                   help='TEST ONLY: a 4 s audio track 1 in front, moving every data LBA (TOC lookup test)')
    a = ap.parse_args()

    tracks, catalog = parse_cue(a.cue)
    print('%s:' % a.cue)
    problems = check(tracks, catalog)
    for level, text in problems:
        print('  %-5s %s' % (level, text))
    errors = [p for p in problems if p[0] == 'error']
    if a.command == 'check':
        if not problems:
            print('  conformant as it is')
        return 1 if errors else 0
    if errors and not (a.relocate_test and all('link the disc with it' in e[1] for e in errors)):
        return 1
    name = a.name or Path(a.cue).stem
    cue = master(tracks, catalog, Path(a.out), name, a.cooked, a.relocate_test)
    print('%s:' % cue)
    rest = check(*parse_cue(cue), quiet=True)
    for level, text in rest:
        print('  %-5s %s' % (level, text))
    if [p for p in rest if p[0] != 'warn']:
        raise SystemExit('pcfx_master: the mastered layout still has problems (a bug)')
    print('  conformant')
    if a.ddp:
        make_ddp(cue, Path(a.ddp), name, a.openddp)
    return 0


if __name__ == '__main__':
    sys.exit(main())
