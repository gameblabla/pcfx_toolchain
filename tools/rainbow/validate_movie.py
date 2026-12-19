#!/usr/bin/env python3
"""validate_movie.py - the emulator gate for a RAINBOW RMV2 movie disc (examples/rainbow-movie).

    validate_movie.py --cue DISC.cue --map PROGRAM.map --movie movie.rmv [--out DIR]
                      [--sector-bytes 2324] [--expect-found toc|linked|search|any]
                      [--max-held 0] [--max-mae 24]

Runs pcfx-headless over the whole movie (plus the BIOS boot and a margin), logging the player's
counters (g_rainbow_stats, found through the linker map: never a hand-computed address) once a
field, and the sound. Then a second run stops in the middle of the movie and its screenshot is
compared with the host decoder's picture of what the counters say is on screen.

Gates (each prints PASS/FAIL; the exit status is 1 when any fails):
  - the movie was found, by the expected route (the drive's TOC by default)
  - every picture was shown, the movie finished playing
  - held fields <= --max-held, late sound chunks == 0, failed reads == 0, lost chunks == 0
  - both ADPCM voices carry sound while the movie plays (when the movie has sound)
  - the mid-movie screenshot matches the host decode (mean absolute error <= --max-mae)

pcfx-headless shows what pcfxemu implements: a pass is not proof for a console (AGENTS.md).
"""
import argparse
import csv
import os
import re
import struct
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
TOOLKIT = Path(os.environ.get('PCFX_TOOLKIT_ROOT') or HERE.parents[1])
sys.path.insert(0, str(HERE))
from rainbow_decode import decode_stream, to_rgb   # noqa: E402

# pcfx-headless allows at most 16 --ram-word flags per run.
STATS_WATCH = (
    ('state', 0),
    ('lba', 1),
    ('found_by', 2),
    ('pictures', 3),
    ('pictures_shown', 4),
    ('fields', 5),
    ('held_fields', 6),
    ('late_sound_chunks', 7),
    ('failed_reads', 8),
    ('longest_read', 9),
    ('least_lead', 10),
    ('chunks', 11),
    ('chunks_read', 12),
    ('data_tracks', 13),
    ('movies_played', 14),
    ('lost_chunks', 20),
)
STATS_FIELDS = tuple(name for name, _ in STATS_WATCH)
FOUND = {'toc': 1, 'linked': 2, 'search': 3}
FIELDS_PER_PICTURE = 4
STRIP_COUNT = 14
ACTIVE_FIELD_HEIGHT = STRIP_COUNT * 16   # 224 lines/field = 448 active lines
FULL_HEIGHT = 480
WIDTH = 256


def symbol(map_path, name):
    for line in open(map_path):
        m = re.match(r'\s*([0-9a-f]+)\s+[0-9a-f]+\s+[0-9a-f]+\s+\d+\s+_?%s$' % re.escape(name), line.strip())
        if m:
            return int(m.group(1), 16)
    raise SystemExit('validate_movie: %s not in %s' % (name, map_path))


def movie_header(path, sector_bytes):
    data = Path(path).read_bytes()
    if data[:4] != b'RMV2':
        raise SystemExit('validate_movie: %s is not an RMV2 RAINBOW movie' % path)
    npic, nchunks, header_sectors, rate = struct.unpack_from('<IIHH', data, 4)
    chunks = [struct.unpack_from('<IHHII', data, 24 + 16 * c) for c in range(nchunks)]
    fields = [struct.unpack_from('<HHHH', data, 24 + 16 * nchunks + 8 * p) for p in range(npic)]
    return data, npic, chunks, fields, rate != 0xFFFF, sector_bytes


def stream_length(data, at):
    """bytes of the 14-strip RAINBOW stream at `at`: each strip is 4 + size + 6 (guard)."""
    end = at
    for _ in range(STRIP_COUNT):
        size = (data[end + 2] << 8) | data[end + 3]
        end += 4 + size + 6
    return end - at


def chunk_for_picture(chunks, picture):
    for first_sector, _nsec, count, first_pic, _snd in chunks:
        if first_pic <= picture < first_pic + count:
            return first_sector
    raise SystemExit('validate_movie: picture %d not in any chunk' % picture)


def host_picture(movie, picture, frame_pair=0):
    data, _npic, chunks, fields, _sound, sector_bytes = movie
    sector = chunk_for_picture(chunks, picture)
    off_e, off_o = fields[picture][frame_pair * 2:frame_pair * 2 + 2]
    rows = []
    for off in (off_e, off_o):
        at = sector * sector_bytes + 4 * off
        rows.append(np.clip(to_rgb(*decode_stream(data[at:at + stream_length(data, at)], ACTIVE_FIELD_HEIGHT)), 0, 255))
    pic = np.zeros((FULL_HEIGHT, WIDTH, 3))
    top = (FULL_HEIGHT - 2 * ACTIVE_FIELD_HEIGHT) // 2
    pic[top:top + 2 * ACTIVE_FIELD_HEIGHT:2] = rows[0]
    pic[top + 1:top + 2 * ACTIVE_FIELD_HEIGHT:2] = rows[1]
    return pic


def run(emu, bios, cue, frames, out, stats_at, result_at=None, screenshot=None, wav=None):
    cmd = [str(emu), '--pcfx', '--frames', str(frames), '--ram-csv', str(out)]
    if bios:
        cmd += ['--bios-dir', str(bios)]
    for _name, word_idx in STATS_WATCH:
        cmd += ['--ram-word', hex(stats_at + 4 * word_idx)]
    if result_at is not None and len(STATS_WATCH) < 16:
        cmd += ['--ram-word', hex(result_at)]
    if screenshot:
        cmd += ['--screenshot', str(screenshot)]
    if wav:
        cmd += ['--wav', str(wav)]
    cmd.append(str(cue))
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if proc.returncode:
        raise SystemExit('validate_movie: emulator failed:\n' + proc.stdout[-2000:])
    rows = []
    with open(out) as f:
        reader = csv.reader(f)
        next(reader)
        for r in reader:
            values = [int(v) for v in r[1:]]
            row = dict(zip(STATS_FIELDS, values[:len(STATS_FIELDS)]))
            row['frame'] = int(r[0])
            if result_at is not None and len(values) > len(STATS_FIELDS):
                rv = values[len(STATS_FIELDS)]
                row['result'] = rv - (1 << 32) if rv >= 1 << 31 else rv
            else:
                row['result'] = 0
            rows.append(row)
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cue', required=True)
    ap.add_argument('--map', required=True)
    ap.add_argument('--movie', required=True)
    ap.add_argument('--out', default='build/validate')
    ap.add_argument('--sector-bytes', type=int, choices=(2048, 2324), default=2324)
    ap.add_argument('--expect-found', choices=('toc', 'linked', 'search', 'any'), default='toc')
    ap.add_argument('--max-held', type=int, default=0)
    ap.add_argument('--max-mae', type=float, default=24.0)
    ap.add_argument('--boot-fields', type=int, default=1200)
    ap.add_argument('--emu', default=str(TOOLKIT / 'toolchain' / 'bin' / 'pcfx-headless'))
    ap.add_argument('--bios', default=os.environ.get('PCFX_BIOS_DIR', ''))
    args = ap.parse_args()

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    bios = args.bios if args.bios and Path(args.bios).exists() else None
    movie = movie_header(args.movie, args.sector_bytes)
    _data, npic, chunks, _fields, has_audio, _sb = movie
    stats_at = symbol(args.map, 'g_rainbow_stats')
    try:
        result_at = symbol(args.map, 'g_last_play_result')
    except SystemExit:
        result_at = None

    total = args.boot_fields + npic * FIELDS_PER_PICTURE + 120
    wav = out / 'sound.wav'
    rows = run(args.emu, bios, args.cue, total, out / 'counters.csv', stats_at, result_at, wav=wav)

    # First pass of the movie: from when pictures start until the movie finishes (state 3 or next movie).
    first = next((i for i, r in enumerate(rows) if r['movies_played'] >= 1 and r['state'] == 2), None)
    if first is None:
        last = rows[-1]
        print('FAIL  movie never started playing (state=%d, found_by=%d, lba=%d, result=%d)' % (
            last['state'], last['found_by'], last['lba'], last['result']))
        raise SystemExit(1)

    end = next(
        (i for i in range(first, len(rows))
         if rows[i]['state'] == 3 or rows[i]['movies_played'] > rows[first]['movies_played']),
        len(rows) - 1,
    )
    play = rows[first:end + 1]
    peak = max(play, key=lambda r: r['pictures_shown'])
    shown_all = (peak['pictures_shown'] >= npic) or (rows[end]['movies_played'] > rows[first]['movies_played'])
    final = rows[end] if rows[end]['state'] == 3 else peak

    # Mid-movie screenshot compared against host decode.
    mid_idx = first + len(play) // 2
    mid_frame = rows[mid_idx]['frame']
    shot_path = out / 'mid.png'
    mid_rows = run(args.emu, bios, args.cue, mid_frame, out / 'mid.csv', stats_at, result_at, screenshot=shot_path)
    mid_stat = mid_rows[-1]
    pic_idx = min(max(mid_stat['pictures_shown'] - 1, 0), npic - 1)
    shot = np.asarray(Image.open(shot_path).convert('RGB'), np.float32)
    if shot.shape[:2] != (FULL_HEIGHT, WIDTH):
        shot = np.asarray(Image.open(shot_path).convert('RGB').resize((WIDTH, FULL_HEIGHT)), np.float32)
    mae0 = float(np.mean(np.abs(shot - host_picture(movie, pic_idx, 0))))
    mae1 = float(np.mean(np.abs(shot - host_picture(movie, pic_idx, 1))))
    mae = min(mae0, mae1)

    # Check both audio channels during playback.
    left_rms = right_rms = 0.0
    if has_audio and wav.exists():
        with wave.open(str(wav)) as wf:
            sr = wf.getframerate()
            pcm = np.frombuffer(wf.readframes(wf.getnframes()), np.int16).reshape(-1, wf.getnchannels()).astype(np.float32)
            s0 = int((rows[first]['frame'] / 59.94) * sr)
            s1 = int((rows[end]['frame'] / 59.94) * sr)
            seg = pcm[max(0, s0):min(len(pcm), s1)]
            if len(seg) and seg.shape[1] >= 2:
                left_rms = float(np.sqrt(np.mean(seg[:, 0] ** 2)))
                right_rms = float(np.sqrt(np.mean(seg[:, 1] ** 2)))

    checks = []

    def check(ok, label, detail):
        checks.append(ok)
        print('%-5s %-30s %s' % ('PASS' if ok else 'FAIL', label, detail))

    found_ok = (final['found_by'] != 0) if args.expect_found == 'any' else (final['found_by'] == FOUND[args.expect_found])
    check(found_ok, 'found_by', 'got=%d expected=%s lba=%d data_tracks=%d' % (
        final['found_by'], args.expect_found, final['lba'], final['data_tracks']))
    check(shown_all, 'pictures_shown', 'peak=%d/%d chunks=%d/%d' % (
        peak['pictures_shown'], npic, final['chunks_read'], len(chunks)))
    check(final['held_fields'] <= args.max_held, 'held_fields', '%d (max %d)' % (
        final['held_fields'], args.max_held))
    check(final['late_sound_chunks'] == 0, 'late_sound_chunks', '%d' % final['late_sound_chunks'])
    check(final['failed_reads'] == 0, 'failed_reads', '%d (lost=%d)' % (
        final['failed_reads'], final['lost_chunks']))
    check(final['lost_chunks'] == 0, 'lost_chunks', '%d' % final['lost_chunks'])
    if has_audio:
        check(left_rms > 50 and right_rms > 50, 'audio_rms', 'L=%.0f R=%.0f' % (left_rms, right_rms))
    check(mae <= args.max_mae, 'mid_screenshot_mae', '%.2f (max %.2f) picture=%d frame=%d' % (
        mae, args.max_mae, pic_idx, mid_frame))
    print('INFO  read_timing                    longest=%d fields least_lead=%d fields' % (
        final['longest_read'], final['least_lead']))

    raise SystemExit(0 if all(checks) else 1)


if __name__ == '__main__':
    main()
