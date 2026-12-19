#!/usr/bin/env python3
"""rainbow_movie.py - any video file (mp4, mkv, ...) as a PC-FX RAINBOW RMV2 movie
for examples/rainbow-movie (src/rainbow_player.c): 256x448 interlaced pictures centered
in 256x480 (8 black lines top and bottom), 29.97 Hz interlaced field pairs with adaptive
holds, and KING ADPCM stereo sound (beam-search encoder with --land), streamed off a
Mode 2 Form 2 (2324 B) or Mode 1 (2048 B) track.

    rainbow_movie.py INPUT OUT.rmv [--sectors 9] [--drive-rate 142]
                     [--sector-bytes 2324 | --mode1] [--fit contain|stretch|crop]
                     [--gain-db DB] [--max-seconds S] [--no-audio] [--cold]
                     [--jobs N] [--chunk N] [--slot-limit N]
                     [--field-so PATH] [--adpcm-enc PATH]
                     [--header OUT.h] [--preview PNG] [--report JSON]

Derived from Time Gal PC-FX's encode.py + field.c + adpcm.c + checks.py.

Picture:
  Each 29.97 Hz frame is scaled to 256x448 (centered in 480 lines: 14 RAINBOW 16-line
  strips per field, 8 black lines above and below), lightly filtered vertically with
  weights (1, 14, 1) / 16 to reduce interlace flicker, and split into even and odd
  fields. Each field is encoded with field.c (DC/AC trellis, NULL runs for black tiles,
  block-edge refinement, coherent odd-field error).

Sound:
  The first audio stream is resampled with soxr to 31468.5 Hz (KING ADPCM rate code 0,
  exactly 525 samples/field), faded and zeroed over its last 64 samples, and encoded per
  channel by king_adpcm_beam.c (--land) so the decoder ends in reset state (0, 0) for
  seamless chaining.

RMV2 file format (little-endian; payloads packed into SECTOR-byte sectors, default 2324):
  Header (header_sectors * SECTOR bytes):
    0   'RMV2'
    4   u32 pictures (four-field timing slots)
    8   u32 chunks
    12  u16 header_sectors
    14  u16 ADPCM rate code (0, or 0xFFFF = no sound)
    16  u32 slot_words (max sound words per chunk per channel)
    20  u32 video_budget (max video bytes per picture)
    24  chunk table, 16 bytes/chunk:
          u32 first_sector, u16 sectors, u16 pictures, u32 first_picture, u32 sound_words
    ..  field table, 8 bytes/picture (four u16 offsets per 4-field slot, in 32-bit units):
          frame0_even, frame0_odd, frame1_even, frame1_odd
  Chunks (each <= 112 Form 2 or 128 Mode 1 sectors):
    left ADPCM words, right ADPCM words, then 4-byte-aligned field records, zero-padded.

With --header OUT.h, emits the RMV2 header plus per-8-sector-group checksums (checks.py)
as a C array (`g_movie_header[]`) ready to compile into the boot program.
"""
import argparse
import ctypes
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
TOOLKIT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import rainbow_codec as codec                      # noqa: E402
from rainbow_decode import decode_stream, to_rgb   # noqa: E402
import checks as rmv_checks                        # noqa: E402

MAGIC = b'RMV2'
WIDTH = 256
FULL_HEIGHT = 480
HEIGHT = 224                # 14 strips * 16 lines per field = 448 active lines
BLOCKS = (HEIGHT // 16) * 96
MAX_STRIP = 2048
RING_WORDS = 0x8000 - 1024
FIELDS_PER_PICTURE = 4
FRAME_RATE = '30000/1001'
RATE_HZ = {0: 31468.5, 1: 15734.25}
FADE_SAMPLES = 256
LAND_SAMPLES = 64
COHERENCE = 0.4
STRENGTHS = (1., 2., 4., 8., 16., 32., 64.)
MARGIN = 0.25
SEEK = 0.3
SLACK = 96
BLOCK = 8

# Module globals updated by configure()
SECTOR = 2324
BANK_SECTORS = (0x20000 * 2) // SECTOR
SOUND_BYTES = 2100          # both channels' ADPCM per 4-field slot at rate code 0
TARGET = 9.0
PAIR_BYTES = math.ceil((TARGET + 0.30) * SECTOR / 4) * 4
FIELD_SO = None


def configure(sector_bytes, target_sectors, has_audio):
    global SECTOR, BANK_SECTORS, SOUND_BYTES, TARGET, PAIR_BYTES
    SECTOR = sector_bytes
    BANK_SECTORS = (0x20000 * 2) // SECTOR
    SOUND_BYTES = 2100 if has_audio else 0
    TARGET = target_sectors
    PAIR_BYTES = math.ceil((TARGET + 0.30) * SECTOR / 4) * 4


def set_target(sectors):
    global TARGET, PAIR_BYTES
    TARGET = sectors
    PAIR_BYTES = math.ceil((TARGET + 0.30) * SECTOR / 4) * 4


# ----------------------------------------------------------------------- host C tools

def write_tables_h(path):
    with open(path, 'w') as f:
        for name in ('HUFF_DC_Y', 'HUFF_DC_UV', 'HUFF_AC_Y', 'HUFF_AC_UV'):
            print('static const int', name + '[256][2]={', file=f)
            for i, (v, n) in getattr(codec, name).items():
                print(f'[{i}]={{{v},{n}}},', file=f)
            print('};', file=f)

        def array(kind, data):
            print('static const', kind, '={', ','.join(map(str, np.ravel(data))), '};', file=f)

        array('int zig[64]', codec.ZIGZAG)
        array('float basis[8][8]', [
            [math.cos((2 * k + 1) * j * math.pi / 16) * 0.25 if j else math.sqrt(2) / 8
             for k in range(8)]
            for j in range(8)
        ])


def build_field_so(explicit=None):
    """Return path to compiled field.so, building it from field.c if needed."""
    if explicit:
        return str(Path(explicit).resolve())
    cache_dir = Path(tempfile.gettempdir()) / ('rainbow-host-%d' % os.getuid())
    cache_dir.mkdir(parents=True, exist_ok=True)
    so_path = cache_dir / 'field.so'
    tables_path = cache_dir / 'tables.h'
    src_path = HERE / 'field.c'
    codec_path = HERE / 'rainbow_codec.py'
    newest = max(src_path.stat().st_mtime, codec_path.stat().st_mtime)
    if not so_path.exists() or so_path.stat().st_mtime < newest:
        cc = os.environ.get('CC_HOST') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            raise SystemExit('rainbow_movie: no host C compiler for field.c (or pass --field-so)')
        write_tables_h(tables_path)
        subprocess.run(
            [cc, '-O3', '-shared', '-fPIC', '-I' + str(cache_dir), str(src_path), '-o', str(so_path), '-lm'],
            check=True,
        )
    return str(so_path)


def adpcm_encoder(explicit=None):
    """Return path to compiled king-adpcm-beam, building from king_adpcm_beam.c if needed."""
    if explicit:
        return str(Path(explicit).resolve())
    installed = TOOLKIT / 'toolchain' / 'bin' / 'king-adpcm-beam'
    if installed.exists():
        return str(installed)
    cache_dir = Path(tempfile.gettempdir()) / ('rainbow-host-%d' % os.getuid())
    cache_dir.mkdir(parents=True, exist_ok=True)
    bin_path = cache_dir / 'king-adpcm-beam'
    src_path = HERE / 'king_adpcm_beam.c'
    if not bin_path.exists() or bin_path.stat().st_mtime < src_path.stat().st_mtime:
        cc = os.environ.get('CC_HOST') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            raise SystemExit('rainbow_movie: no host C compiler for king_adpcm_beam.c (or pass --adpcm-enc)')
        subprocess.run([cc, '-O2', '-o', str(bin_path), str(src_path)], check=True)
    return str(bin_path)


# ------------------------------------------------------------------------------ input

def probe(path):
    out = subprocess.run(
        ['ffprobe', '-v', 'error', '-show_entries', 'stream=codec_type:format=duration',
         '-of', 'json', str(path)],
        check=True, stdout=subprocess.PIPE,
    ).stdout
    info = json.loads(out)
    has_audio = any(s.get('codec_type') == 'audio' for s in info.get('streams', []))
    try:
        duration = float(info['format']['duration'])
    except (KeyError, ValueError, TypeError):
        duration = None
    return has_audio, duration


def video_filter(fit):
    square = 'scale=iw*sar:ih,setsar=1'
    if fit == 'stretch':
        frame = 'scale=640:480:flags=lanczos'
    elif fit == 'crop':
        frame = 'scale=640:480:force_original_aspect_ratio=increase:flags=lanczos,crop=640:480'
    else:
        frame = ('scale=640:480:force_original_aspect_ratio=decrease:flags=lanczos,'
                 'pad=640:480:(ow-iw)/2:(oh-ih)/2:black')
    return '%s,fps=%s,%s,scale=%d:%d:flags=lanczos,crop=%d:%d:0:%d' % (
        square, FRAME_RATE, frame, WIDTH, FULL_HEIGHT, WIDTH, 2 * HEIGHT, 240 - HEIGHT
    )


def read_frames(path, fit, max_seconds):
    cmd = ['ffmpeg', '-v', 'error', '-i', str(path)]
    if max_seconds:
        cmd += ['-t', str(max_seconds)]
    cmd += ['-map', '0:v:0', '-vf', video_filter(fit), '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-']
    size = WIDTH * (2 * HEIGHT) * 3
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as proc:
        while True:
            raw = proc.stdout.read(size)
            if len(raw) < size:
                break
            yield np.frombuffer(raw, np.uint8).reshape(2 * HEIGHT, WIDTH, 3)
    if proc.returncode:
        raise SystemExit('rainbow_movie: ffmpeg failed on %s' % path)


def sound(path, rate_code, samples, gain_db, max_seconds, encoder):
    """-> (left, right) KING ADPCM bytes, exactly `samples` samples each, landed in (0, 0)."""
    out_hz = int(round(RATE_HZ[rate_code]))
    cmd = ['ffmpeg', '-v', 'error', '-i', str(path)]
    if max_seconds:
        cmd += ['-t', str(max_seconds)]
    filters = 'aresample=resampler=soxr'
    if gain_db:
        filters = 'volume=%gdB,%s' % (gain_db, filters)
    cmd += ['-map', '0:a:0', '-af', filters, '-ac', '2', '-ar', str(out_hz), '-f', 's16le', '-']
    pcm = subprocess.run(cmd, check=True, stdout=subprocess.PIPE).stdout
    stereo = np.frombuffer(pcm, np.int16).reshape(-1, 2).astype(np.float64)
    if len(stereo) < samples:
        stereo = np.concatenate([stereo, np.zeros((samples - len(stereo), 2))])
    stereo = stereo[:samples]
    if samples > FADE_SAMPLES + LAND_SAMPLES:
        stereo[-FADE_SAMPLES - LAND_SAMPLES:-LAND_SAMPLES] *= np.linspace(1, 0, FADE_SAMPLES)[:, None]
        stereo[-LAND_SAMPLES:] = 0
    stereo = np.clip(np.rint(stereo), -32768, 32767).astype(np.int16)

    def code(c):
        p = subprocess.run(
            [encoder, str(rate_code), '--land'],
            input=np.ascontiguousarray(stereo[:, c]).tobytes(),
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        if p.stderr.split() != [b'end', b'0', b'0']:
            raise SystemExit('rainbow_movie: ADPCM did not land: %s' % p.stderr.decode().strip())
        return p.stdout[:samples // 2]

    with ThreadPoolExecutor(2) as pool:
        return list(pool.map(code, range(2)))


# -------------------------------------------------------------------- picture coding

def flicker_filter(frame):
    frame = frame.astype(np.uint16)
    pad = np.pad(frame, ((1, 1), (0, 0), (0, 0)), mode='edge')
    return ((pad[:-2] + 14 * frame + pad[2:] + 8) >> 4).astype(np.uint8)


def interlace(frames):
    fields = []
    drawings = []
    previous = None
    for frame in frames:
        filtered = flicker_filter(frame)
        if previous is not None:
            delta = filtered.astype(np.float32) - previous
            if np.mean(delta * delta) <= 16 and np.mean(abs(delta)) <= 1.75:
                drawings.append(drawings[-1])
                continue
        previous = filtered
        drawings.append(len(fields) // 2)
        fields.extend(np.ascontiguousarray(filtered[p::2]) for p in (0, 1))
    if len(drawings) % 2:
        drawings.append(drawings[-1])
    return fields, drawings


def prepare(lib, fields):
    ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)

    def sub(c):
        return (c.reshape(HEIGHT // 2, 2, 128, 2).sum((1, 3)) >> 2).astype('uint8').tobytes()

    coeffs = []
    for rgb in fields:
        y, u, v = codec.pcfx_yuv(np.ascontiguousarray(rgb)).transpose(2, 0, 1)
        src = np.frombuffer(y.tobytes() + sub(u) + sub(v), np.uint8)
        c = np.empty((BLOCKS, 64), np.float32)
        lib.transform(ptr(src), ptr(c))
        coeffs.append(c)
    return coeffs


class Coder:
    def __init__(self, quality=False):
        self.lib = ctypes.CDLL(FIELD_SO)
        self.code = self.lib.code_quality if quality else self.lib.code
        self.buf = ctypes.create_string_buffer(32768 + 512)
        self.err = np.empty((BLOCKS, 64), np.float32)

    def field(self, c, strength, e=None):
        ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)
        while True:
            sz = self.code(ptr(c), self.buf, ctypes.c_float(strength), ptr(e) if e is not None else None)
            if sz:
                return self.buf.raw[:sz]
            strength *= 1.08

    def at(self, coeffs, strength):
        streams = []
        for even, odd in zip(coeffs[::2], coeffs[1::2]):
            streams.append(self.field(even, strength, self.err))
            streams.append(self.field(np.ascontiguousarray(odd + COHERENCE * self.err), strength))
        return streams


def stream_bytes(streams):
    return sum((len(s) + 3) & ~3 for s in streams)


def encode_chunk(job, quality=False):
    fields, budget, guess = job if len(job) == 3 else (*job, None)
    coder = Coder(quality)
    coeffs = prepare(coder.lib, fields)
    fits = lambda streams: stream_bytes(streams) <= budget
    if guess:
        lo, hi = guess / 1.25, guess * 1.25
        best = coder.at(coeffs, hi)
        while not fits(best):
            lo, hi = hi, hi * 1.25
            if hi > 4096:
                raise ValueError('chunk exceeds budget')
            best = coder.at(coeffs, hi)
        if lo < hi / 1.25 - 1e-6:
            lo = hi / 1.25
    else:
        lo, hi = 0., 8.
        best = coder.at(coeffs, hi)
        while not fits(best):
            lo, hi = hi, hi * 2
            if hi > 4096:
                raise ValueError('chunk exceeds budget')
            best = coder.at(coeffs, hi)
    for _ in range(14):
        mid = (lo + hi) / 2
        streams = coder.at(coeffs, mid)
        if fits(streams):
            best, hi = streams, mid
        else:
            lo = mid
        if hi - lo < 0.02 * hi:
            break
    return 4, best, [4] * len(fields), 0


def encode_pair(job):
    fields, budget = job
    _, pair, _, _ = encode_chunk(job, quality=True)
    if stream_bytes(pair) >= TARGET * SECTOR:
        return pair
    coder = Coder(True)
    even, odd = prepare(coder.lib, fields)

    def fit(coeff, room, err=None):
        lo, hi = 0., 64.
        best = coder.field(coeff, hi, err)
        for _ in range(14):
            mid = (lo + hi) / 2
            stream = coder.field(coeff, mid, err)
            if stream_bytes([stream]) <= room:
                best, hi = stream, mid
            else:
                lo = mid
        if err is not None:
            coder.field(coeff, hi, err)
        return best

    left = fit(even, budget // 2, coder.err)
    right = fit(odd + COHERENCE * coder.err, budget - stream_bytes([left]))
    alternative = [left, right]
    if stream_bytes(pair) < stream_bytes(alternative) <= budget:
        return alternative
    return pair


# -------------------------------------------------------------------------- planning

def sectors_of(n, video):
    return math.ceil((SOUND_BYTES * n + video + SLACK) / SECTOR)


def streams_in_time(chunks, rate, cold=False, handoff=True):
    fps = 60000 / 1001 / 4
    due = [first / fps for first, _, _ in chunks]
    arrive = 0.
    for c in range(2 if cold else 1, len(chunks)):
        free = due[c - 2] if c >= 3 else 0.
        arrive = max(arrive, free) + sectors_of(chunks[c][1], chunks[c][2]) / rate
        if arrive > due[c] - MARGIN:
            return False
    if handoff and len(chunks) >= 3:
        end = (chunks[-1][0] + chunks[-1][1]) / fps
        if max(arrive, due[-2]) + SEEK + BANK_SECTORS / rate > end - MARGIN:
            return False
    return True


def cadence_options(fields, drawings):
    @lru_cache(maxsize=6)
    def proxy(d):
        return (fields[2 * d][:, ::2].astype(np.float32) + fields[2 * d + 1][:, 1::2]) * 0.5

    @lru_cache(maxsize=12)
    def distance(a, b):
        if a == b:
            return 0.
        delta = proxy(a) - proxy(b)
        return float(np.mean(delta * delta))

    options = []
    for i, a in enumerate(drawings):
        choices = [(i + 1, a, 0.)]
        if i + 1 < len(drawings):
            b = drawings[i + 1]
            ab = distance(a, b)
            choices.append((i + 2, a, ab))
            if i + 2 < len(drawings):
                c = drawings[i + 2]
                if a != c or a == b:
                    choices.append((i + 3, b, ab + distance(b, c)))
                if a == b == c:
                    for end in range(i + 4, min(i + 40, len(drawings)) + 1):
                        if drawings[end - 1] != a:
                            break
                        choices.append((end, a, 0.))
        options.append(choices)
    return options


def cadence_banks(options, first, limit):
    start = first * 2
    length = min(2 * limit, len(options) - start)
    best = [{} for _ in range(length + 1)]
    best[0][0] = (0., [])
    for i in range(length):
        for end, d, error in options[start + i]:
            j = end - start
            if j > length:
                break
            for used, (loss, path) in best[i].items():
                if used >= BANK_SECTORS * SECTOR // PAIR_BYTES:
                    continue
                cost = loss + error + 32.
                old = best[j].get(used + 1)
                if old is None or cost < old[0]:
                    best[j][used + 1] = (cost, path + [(d, j - i)])
    for count in range(1, length // 2 + 1):
        lowest = math.inf
        for used, (cost, path) in sorted(best[2 * count].items()):
            sec = sectors_of(count, used * PAIR_BYTES)
            if sec > BANK_SECTORS:
                break
            if cost < lowest:
                yield count, sec, cost, path
                lowest = cost


def cadence_plan(fields, drawings, cap, rate, cold=False, slot_limit=20):
    options = cadence_options(fields, drawings)
    n = len(drawings) // 2
    ticks = rate * 4 * 1001 / 60000
    limit = min(20, (RING_WORDS // 3) // 525) if SOUND_BYTES else 20
    finish = n * ticks - (MARGIN + SEEK) * rate - BANK_SECTORS
    states = [{} for _ in range(n + 1)]
    states[0][0] = (0., 0., [])
    for first in range(n):
        if not states[first]:
            continue
        banks = list(cadence_banks(options, first, limit))
        for cost, arrive, path in states[first].values():
            preload = len(path) < (2 if cold else 1)
            start = max(arrive, path[-2][0] * ticks if len(path) >= 3 else 0.)
            deadline = first * ticks - MARGIN * rate
            if len(path) >= 2:
                deadline = min(deadline, finish)
            available = cap if preload else deadline - start
            for count, sec, loss, pairs in banks:
                end = first + count
                if sec > available or (end < n and path and
                                       (first * ticks > finish or path[-1][1] > slot_limit)):
                    continue
                done = 0. if preload else start + sec
                key = (min(len(path) + 1, 3), int(done // 4))
                total = cost + loss + 100.
                old = states[end].get(key)
                if old is None or total < old[0]:
                    states[end][key] = (total, done, path + [(first, count, sec, pairs)])
        states[first].clear()
    if not states[n]:
        raise ValueError(f'cannot reserve {TARGET:g} sectors per drawing within the drive deadlines')
    path = min(states[n].values(), key=lambda x: x[0])[2]

    arrivals = []
    for i, (first, count, sec, pairs) in enumerate(path):
        start = max(arrivals[-1] if arrivals else 0., path[i - 2][0] * ticks if i >= 3 else 0.)
        arrivals.append(0. if i < (2 if cold else 1) else start + sec)
    deadline = finish if len(path) >= 3 else math.inf
    expanded = []
    for i in reversed(range(len(path))):
        first, count, sec, pairs = path[i]
        if i < (2 if cold else 1):
            room = cap
        else:
            deadline = min(deadline, first * ticks - MARGIN * rate)
            free = path[i - 2][0] * ticks if i >= 3 else 0.
            room = math.floor(deadline - max(free, arrivals[i - 1]))
        room = min(room, BANK_SECTORS, sectors_of(count, len(pairs) * 12 * SECTOR))
        assert room >= sec
        sec = room
        expanded.append((first, count, sec * SECTOR - count * SOUND_BYTES - SLACK, pairs))
        deadline -= sec
    result = expanded[::-1]
    assert streams_in_time([c[:3] for c in result], rate, cold)
    return result


# ------------------------------------------------------------------ preview / header

def render_preview(movie_bytes, chunks, field_table_bytes, npic, sector_bytes, out_path):
    from PIL import Image
    count = min(5, npic)
    indices = [int(round(i * (npic - 1) / max(1, count - 1))) for i in range(count)]
    tiles = []
    for p in indices:
        chunk_idx = next(i for i, (f, c, _, _) in enumerate(chunks) if f <= p < f + c)
        first_sector = chunks[chunk_idx][2]
        off_e, off_o = struct.unpack_from('<HH', field_table_bytes, 8 * p)
        rows = []
        for off in (off_e, off_o):
            at = first_sector * sector_bytes + 4 * off
            end = at
            for _ in range(14):
                sz = (movie_bytes[end + 2] << 8) | movie_bytes[end + 3]
                end += 4 + sz + 6
            rows.append(np.clip(to_rgb(*decode_stream(movie_bytes[at:end], HEIGHT)), 0, 255))
        pic = np.zeros((FULL_HEIGHT, WIDTH, 3), np.uint8)
        top = 240 - HEIGHT
        pic[top:top + 2 * HEIGHT:2] = rows[0]
        pic[top + 1:top + 2 * HEIGHT:2] = rows[1]
        tiles.append(pic)
    strip = np.concatenate(tiles, axis=1)
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(strip).save(out_path)


def write_c_header(path, header_with_checks, movie_name, sector_bytes, copies, npic, nchunks, total_sectors, rate):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    words = struct.unpack('<%dI' % (len(header_with_checks) // 4), header_with_checks)
    lines = [
        '/* generated by tools/rainbow/rainbow_movie.py from %s */' % movie_name,
        '#ifndef MOVIE_HEADER_H',
        '#define MOVIE_HEADER_H',
        '#include <stdint.h>',
        '',
        '#define MOVIE_SECTOR_BYTES %du' % sector_bytes,
        '#define MOVIE_COPY_SECTORS %du' % (total_sectors if copies >= 2 else 0),
        '#define MOVIE_PICTURES     %du' % npic,
        '#define MOVIE_CHUNKS       %du' % nchunks,
        '#define MOVIE_SECTORS      %du' % total_sectors,
        '#define MOVIE_HAS_AUDIO    %d' % (0 if rate == 0xFFFF else 1),
        '',
        'static const uint32_t g_movie_header[%d] = {' % len(words),
    ]
    for i in range(0, len(words), 8):
        chunk_w = ', '.join('0x%08Xu' % w for w in words[i:i + 8])
        lines.append('    ' + chunk_w + ',')
    lines.append('};')
    lines.append('#endif')
    Path(path).write_text('\n'.join(lines) + '\n')


def main():
    global FIELD_SO
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('input', help='any video file ffmpeg reads')
    ap.add_argument('out', help='output .rmv file (RMV2)')
    ap.add_argument('--sectors', type=float, default=9.0,
                    help='target video sectors per drawing (default: 9.0)')
    ap.add_argument('--drive-rate', type=float, default=142.0,
                    help='drive streaming rate budget in sectors/s (default: 142)')
    ap.add_argument('--sector-bytes', type=int, choices=(2048, 2324), default=2324,
                    help='2324 for Mode 2 Form 2 (default), 2048 for Mode 1')
    ap.add_argument('--mode1', action='store_true', help='alias for --sector-bytes 2048')
    ap.add_argument('--fit', choices=('contain', 'stretch', 'crop'), default='contain')
    ap.add_argument('--gain-db', type=float, default=0.0)
    ap.add_argument('--max-seconds', type=float, default=0.0)
    ap.add_argument('--no-audio', action='store_true')
    ap.add_argument('--cold', action='store_true',
                    help='clip always starts cold (Rainbow_Play): both first chunks preloaded')
    ap.add_argument('--chunk', type=int, default=0,
                    help='startup bank cap expressed as fixed 8-sector chunks (0 = auto)')
    ap.add_argument('--slot-limit', type=int, choices=range(1, 21), default=20,
                    help='maximum four-field slots per chunk before handoff chunks')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 1)
    ap.add_argument('--copies', type=int, default=2,
                    help='number of movie copies written by f2track.py (for MOVIE_COPY_SECTORS)')
    ap.add_argument('--field-so', help='path to prebuilt field.so')
    ap.add_argument('--adpcm-enc', help='path to prebuilt king-adpcm-beam')
    ap.add_argument('--header', help='write C header with RMV2 header + per-group checks')
    ap.add_argument('--preview', help='write 5-picture host-decoded preview PNG')
    ap.add_argument('--report', help='write JSON encoding report')
    args = ap.parse_args()

    sector_bytes = 2048 if args.mode1 else args.sector_bytes
    has_audio_src, _ = probe(args.input)
    has_audio = has_audio_src and not args.no_audio
    rate_code = 0 if has_audio else 0xFFFF
    configure(sector_bytes, args.sectors, has_audio)
    FIELD_SO = build_field_so(args.field_so)

    base_chunk = args.chunk or 14
    cap_sectors = min(BANK_SECTORS, math.ceil(base_chunk * (8 * 2048 + SOUND_BYTES) / SECTOR) + 1)

    fields, drawings = interlace(read_frames(args.input, args.fit, args.max_seconds))
    if not fields:
        raise SystemExit('rainbow_movie: no pictures in %s' % args.input)
    n = len(drawings) // 2
    sources = np.searchsorted(drawings, np.arange(len(fields) // 2)).tolist()

    while True:
        try:
            schedule = cadence_plan(fields, drawings, cap_sectors, args.drive_rate, args.cold, args.slot_limit)
            break
        except ValueError:
            if TARGET <= 5.5:
                raise
            print(f'rainbow_movie: {TARGET:g} sectors/drawing does not stream, trying {TARGET - 0.25:g}',
                  file=sys.stderr)
            set_target(TARGET - 0.25)

    cap_sectors = BANK_SECTORS
    chunks_meta = []
    jobs = []
    new_drawings = []
    for first, count, budget, pairs in schedule:
        chunks_meta.append((first, count, budget, pairs))
        for d, duration in pairs:
            new_drawings.extend([len(jobs)] * duration)
            jobs.append((fields[2 * d:2 * d + 2], budget // len(pairs)))

    with ThreadPoolExecutor(args.jobs) as pool:
        records = list(pool.map(encode_pair, jobs))

    encoded = []
    for first, count, _, _ in chunks_meta:
        part = records[new_drawings[first * 2]:new_drawings[2 * (first + count) - 1] + 1]
        encoded.append([s for pair in part for s in pair])
    del fields

    if has_audio:
        samples = (n * 525 * 4) & ~3
        snd = sound(args.input, 0, samples, args.gain_db, args.max_seconds, adpcm_encoder(args.adpcm_enc))
    else:
        snd = (b'', b'')

    header_bytes = 24 + 16 * len(chunks_meta) + 8 * n
    header_sectors = (header_bytes + SECTOR - 1) // SECTOR
    body = bytearray()
    table = bytearray()
    field_table = bytearray()
    slot = 0
    sector = header_sectors
    per_picture = 0
    report = []
    placed_chunks = []

    for (first, count, budget, pairs), streams in zip(chunks_meta, encoded):
        if has_audio:
            w0 = first * 525
            w1 = min((first + count) * 525, len(snd[0]) // 2)
            sound_words = w1 - w0
            blob = bytearray(snd[0][2 * w0:2 * w1] + snd[1][2 * w0:2 * w1])
        else:
            sound_words = 0
            blob = bytearray()
        slot = max(slot, sound_words)
        offsets = []
        for s in streams:
            while len(blob) & 3:
                blob.append(0)
            offsets.append(len(blob) // 4)
            blob += s
        if offsets[-1] > 0xFFFF:
            raise SystemExit('rainbow_movie: chunk at picture %d too large for field table' % first)
        blob += b'\0' * (-len(blob) % SECTOR)
        nsec = len(blob) // SECTOR
        if nsec > cap_sectors or (has_audio and 3 * sound_words > RING_WORDS):
            raise SystemExit('rainbow_movie: chunk at picture %d: %d sectors, %d sound words' % (first, nsec, sound_words))
        table += struct.pack('<IHHII', sector, nsec, count, first, sound_words)
        placed_chunks.append((first, count, sector, nsec))
        for drawing in new_drawings[2 * first:2 * (first + count)]:
            k = 2 * (drawing - new_drawings[2 * first])
            field_table += struct.pack('<HH', offsets[k], offsets[k + 1])
        body += blob
        sector += nsec
        video = stream_bytes(streams)
        per_picture = max(per_picture, -(-video // count))
        report.append(dict(
            first=first, pictures=count, sectors=nsec, video_bytes=video,
            drawings=[dict(source=sources[d], frames=t, bytes=stream_bytes(streams[2 * i:2 * i + 2]))
                      for i, (d, t) in enumerate(pairs)],
        ))

    head = struct.pack('<4sIIHHII', MAGIC, n, len(chunks_meta), header_sectors, rate_code, slot, per_picture)
    head += table + field_table
    head += b'\0' * (header_sectors * SECTOR - len(head))
    movie_bytes = bytes(head) + bytes(body)

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_bytes(movie_bytes)

    if args.header:
        # checks.movie_header expects rate==0; for --no-audio we still append the per-group checks directly
        if has_audio:
            hdr_checks = rmv_checks.movie_header(movie_bytes, SECTOR)
        else:
            hdr_size = 24 + 16 * len(chunks_meta) + 8 * n
            hdr_checks = bytearray(movie_bytes[:hdr_size])
            for _, _, first_sec, nsec in placed_chunks:
                hdr_checks += rmv_checks.checks(movie_bytes[first_sec * SECTOR:(first_sec + nsec) * SECTOR], SECTOR)
        write_c_header(args.header, hdr_checks, Path(args.input).name,
                       SECTOR, args.copies, n, len(chunks_meta), sector, rate_code)

    if args.preview:
        render_preview(movie_bytes, placed_chunks, field_table, n, SECTOR, args.preview)

    if args.report:
        Path(args.report).parent.mkdir(parents=True, exist_ok=True)
        Path(args.report).write_text(json.dumps(report, indent=1) + '\n')

    seconds = n * 4 * 1001 / 60000
    sizes = [p['bytes'] for r in report for p in r['drawings']]
    print('%s: RMV2 %d pictures (%.1f s), %d chunks, %d sectors (%d B/sector, %.1f sec/s), '
          '%d drawings (%.2f/s, %.2f mean video sec/drawing)' % (
              args.out, n, seconds, len(chunks_meta), sector, SECTOR, sector / seconds,
              len(sizes), len(sizes) / seconds, float(np.mean(sizes)) / SECTOR,
          ))


if __name__ == '__main__':
    main()
