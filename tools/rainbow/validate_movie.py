#!/usr/bin/env python3
"""validate_movie.py - the emulator gate for a RAINBOW movie disc (examples/rainbow-movie).

    validate_movie.py --cue DISC.cue --map PROGRAM.map --movie movie.rmv [--out DIR]
                      [--expect-found toc|linked|search|any] [--max-held 0] [--max-mae 24]

Runs pcfx-headless over the whole movie (plus the BIOS boot and a margin), logging the player's
counters (g_rainbow_stats, found through the linker map: never a hand-computed address) once a
field, and the sound. Then a second run stops in the middle of the movie and its screenshot is
compared with the host decoder's picture of what the counters say is on screen.

Gates (each prints PASS/FAIL; the exit status is 1 when any fails):
  - the movie was found, by the expected route (the drive's TOC by default)
  - every picture was shown, the movie ended, Play_Video returned RAINBOW_OK
  - held fields <= --max-held, late sound chunks == 0, failed reads == 0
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

STATS_FIELDS = ('state', 'lba', 'found_by', 'pictures', 'pictures_shown', 'fields', 'held_fields',
                'late_sound_chunks', 'failed_reads', 'longest_read', 'least_lead', 'chunks',
                'chunks_read', 'data_tracks', 'movies_played')
FOUND = {'toc': 1, 'linked': 2, 'search': 3}
FIELDS_PER_PICTURE = 4


def symbol(map_path, name):
    for line in open(map_path):
        m = re.match(r'\s*([0-9a-f]+)\s+[0-9a-f]+\s+[0-9a-f]+\s+\d+\s+_?%s$' % re.escape(name), line.strip())
        if m:
            return int(m.group(1), 16)
    raise SystemExit('validate_movie: %s not in %s' % (name, map_path))


def movie_header(path):
    data = Path(path).read_bytes()
    if data[:4] != b'RMV1':
        raise SystemExit('validate_movie: %s is not a RAINBOW movie (RMV1)' % path)
    npic, nchunks, header_sectors, rate = struct.unpack_from('<IIHH', data, 4)
    chunks = [struct.unpack_from('<IHHII', data, 24 + 16 * c) for c in range(nchunks)]
    fields = [struct.unpack_from('<HH', data, 24 + 16 * nchunks + 4 * p) for p in range(npic)]
    return data, npic, chunks, fields, rate != 0xFFFF


def stream_length(data, at):
    """bytes of the 15-strip RAINBOW stream at `at`: each strip is 4 + size + 6 (guard)"""
    end = at
    for _ in range(15):
        size = (data[end + 2] << 8) | data[end + 3]
        end += 4 + size + 6
    return end - at


def host_picture(movie, picture):
    data, _npic, chunks, fields, _sound = movie
    per_chunk = chunks[0][2]
    sector = chunks[picture // per_chunk][0]
    rows = []
    for parity in (0, 1):
        at = sector * 2048 + 4 * fields[picture][parity]
        rows.append(np.clip(to_rgb(*decode_stream(data[at:at + stream_length(data, at)], 240)), 0, 255))
    pic = np.zeros((480, 256, 3))
    pic[0::2], pic[1::2] = rows[0], rows[1]
    return pic


def run(emu, bios, cue, frames, out, stats_at, result_at, screenshot=None, wav=None):
    cmd = [str(emu), '--pcfx', '--frames', str(frames), '--ram-csv', str(out)]
    if bios:
        cmd += ['--bios-dir', str(bios)]
    for k in range(len(STATS_FIELDS)):
        cmd += ['--ram-word', hex(stats_at + 4 * k)]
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
            row = dict(zip(STATS_FIELDS, values))
            row['frame'] = int(r[0])
            row['result'] = values[-1] - (1 << 32) if values[-1] >= 1 << 31 else values[-1]
            rows.append(row)
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cue', required=True)
    ap.add_argument('--map', required=True)
    ap.add_argument('--movie', required=True)
    ap.add_argument('--out', default='build/validate')
    ap.add_argument('--expect-found', choices=('toc', 'linked', 'search', 'any'), default='toc')
    ap.add_argument('--max-held', type=int, default=0)
    ap.add_argument('--max-mae', type=float, default=24.0)
    ap.add_argument('--boot-frames', type=int, default=2400, help='emulated fields allowed for the BIOS boot and the first reads')
    ap.add_argument('--bios-dir', default=os.environ.get('PCFX_BIOS_DIR'))
    ap.add_argument('--emu', default=os.environ.get('PCFX_HEADLESS') or str(TOOLKIT / 'toolchain/bin/pcfx-headless'))
    a = ap.parse_args()

    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    movie = movie_header(a.movie)
    npic, has_sound = movie[1], movie[4]
    stats_at = symbol(a.map, 'g_rainbow_stats')
    result_at = symbol(a.map, 'g_last_play_result')
    frames = a.boot_frames + npic * FIELDS_PER_PICTURE + 120

    print('validate_movie: %d pictures, %d fields; running %d frames' % (npic, npic * FIELDS_PER_PICTURE, frames))
    rows = run(a.emu, a.bios_dir, a.cue, frames, out / 'stats.csv', stats_at, result_at, wav=out / 'run.wav')

    failures = []

    def gate(name, ok, detail):
        print('%s  %-28s %s' % ('PASS' if ok else 'FAIL', name, detail))
        if not ok:
            failures.append(name)

    # The first pass only (the example plays the movie again after it ends).
    done = [r for r in rows if r['movies_played'] >= 1]
    first_done = done[0] if done else None
    playing = [r for r in rows if r['state'] == 2 and (first_done is None or r['frame'] < first_done['frame'])]
    last = playing[-1] if playing else (rows[-1] if rows else {})
    found = last.get('found_by', 0)
    want = FOUND.get(a.expect_found)
    gate('movie found', found in (1, 2, 3) and (want is None or found == want),
         'found_by=%d (1 TOC, 2 linked LBA, 3 searched) at LBA %d; TOC data tracks %d'
         % (found, last.get('lba', 0), last.get('data_tracks', 0)))
    gate('movie ended', first_done is not None,
         'first end at frame %s' % (first_done['frame'] if first_done else '-'))
    gate('every picture shown', bool(playing) and last['pictures_shown'] == npic,
         '%d of %d' % (last.get('pictures_shown', 0), npic))
    gate('Play_Video result', first_done is not None and first_done['result'] == 0,
         'result=%s' % (first_done['result'] if first_done else '-'))
    gate('held fields', bool(playing) and last['held_fields'] <= a.max_held,
         '%d (max %d)' % (last.get('held_fields', -1), a.max_held))
    gate('late sound chunks', bool(playing) and last['late_sound_chunks'] == 0, str(last.get('late_sound_chunks', -1)))
    gate('failed reads', bool(playing) and last['failed_reads'] == 0, str(last.get('failed_reads', -1)))
    if playing:
        print('      longest chunk read %d fields; least lead %d fields; %d chunks'
              % (last['longest_read'], last['least_lead'], last['chunks']))

    if has_sound and playing:
        with wave.open(str(out / 'run.wav')) as w:
            rate = w.getframerate()
            pcm = np.frombuffer(w.readframes(w.getnframes()), np.int16).reshape(-1, 2).astype(np.float64)
        start = playing[0]['frame'] + 30
        end = playing[-1]['frame'] - 30
        seg = pcm[int(start / 59.94 * rate):int(end / 59.94 * rate)]
        rms = seg.std(axis=0) if len(seg) else np.zeros(2)
        gate('sound on both voices', len(seg) > 0 and rms[0] > 50 and rms[1] > 50,
             'rms left %.0f, right %.0f' % (rms[0], rms[1]))

    # The screenshot: a frame in the middle whose picture held for the fields round it.
    if playing:
        mid = playing[len(playing) // 2]['frame']
        by_frame = {r['frame']: r for r in rows}
        pick = None
        for f in range(mid, playing[-1]['frame']):
            window = [by_frame.get(f + d) for d in (-2, -1, 0, 1)]
            if all(w and w['state'] == 2 for w in window) and len({w['pictures_shown'] for w in window}) == 1:
                pick = f
                break
        if pick is None:
            gate('mid-movie picture', False, 'no steady frame found')
        else:
            shot_path = out / 'mid.png'
            run(a.emu, a.bios_dir, a.cue, pick + 1, out / 'mid.csv', stats_at, result_at, screenshot=shot_path)
            picture = by_frame[pick]['pictures_shown'] - 1
            shot = np.asarray(Image.open(shot_path).convert('RGB'), dtype=np.float64)
            want_pic = host_picture(movie, picture)
            if shot.shape != want_pic.shape:
                gate('mid-movie picture', False, 'screenshot is %s, expected 480x256' % (shot.shape,))
            else:
                mae = float(np.abs(shot - want_pic).mean())
                Image.fromarray(np.concatenate([shot, want_pic], axis=1).astype(np.uint8)).save(out / 'mid_vs_host.png')
                gate('mid-movie picture', mae <= a.max_mae,
                     'picture %d at frame %d: mean abs error %.2f (max %.1f); %s'
                     % (picture, pick, mae, a.max_mae, out / 'mid_vs_host.png'))

    print('validate_movie: %s (emulator only; not proof for a console)' % ('PASS' if not failures else 'FAIL: ' + ', '.join(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
