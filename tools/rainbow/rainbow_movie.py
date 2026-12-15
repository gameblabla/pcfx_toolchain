#!/usr/bin/env python3
"""rainbow_movie.py - any video file (mp4, mkv, ...) as a PC-FX RAINBOW movie (.rmv) for
examples/rainbow-movie (src/rainbow_player.c): 256x480 interlaced pictures at 14.985 a second and
KING ADPCM stereo sound, streamed off the disc at up to ~8 sectors a picture.

    rainbow_movie.py INPUT OUT.rmv [--sectors 8] [--fit contain|stretch|crop] [--rate 0|1]
                     [--no-audio] [--max-seconds S] [--gain-db DB] [--jobs N]
                     [--preview PNG] [--report JSON] [--header OUT.h]

Ported from XenoSaga's tools/assets/mkmovie.py (the player measured 0 held pictures, 0 late
sound chunks and 0 failed reads over a 748-picture movie at 8 sectors a picture in pcfx-headless;
not yet run on a console). The input is anything ffmpeg reads.

Picture. ffmpeg resamples the source to 30000/2002 pictures a second (14.985: one picture every
4 fields of the 59.94 Hz interlaced display, so the movie's clock IS the field clock) and scales
it into the 4:3 frame the PC-FX shows (256x480 pixels are not square: --fit contain letterboxes a
wide source, stretch fills, crop cuts the sides). Each picture is split into its even rows (shown
in the even field) and odd rows (the odd field); each 256x240 half is one complete RAINBOW frame
(rainbow_codec.py, MPCONV-conformant), decoded once per field.

Sound. The first audio stream, resampled by ffmpeg (soxr) to the KING ADPCM rate (code 0: the
master clock / 682.5 = 31468.5 Hz, exactly 525 samples a field; code 1: half) and coded per
channel by king_adpcm_enc.c; left on ADPCM voice 0, right on voice 1. Its length is cut or padded
to the pictures' (4 fields x 525 samples a picture at code 0).

Rate control. Chunks of --chunk pictures (default: the most whose video budget and sound fit
one of the player's 128-sector KRAM banks: 20 at 5 sectors a picture, 15 at 7, 14 at 8), each
one disc READ. One RAINBOW scale for every field of a chunk: the finest whose chunk fits
sectors * 2048 bytes a picture on average (a field illegal at that scale, or with a strip over
2 KB, takes the next coarser one). A chunk that fits at no scale is softened (Gaussian blur,
radius 0.7 up to 4) until it does; the report counts those chunks.

The movie file (little-endian; 2048-byte sectors; it starts on a sector of its own):
  header, header_sectors long:
    0   'RMV1'
    4   u32 pictures
    8   u32 chunks
    12  u16 header_sectors
    14  u16 ADPCM rate code (0, 1; 0xFFFF = no sound)
    16  u32 slot_words: the most sound words a chunk carries per channel
    20  u32 video budget in bytes a picture (sectors * 2048)
    24  chunk table, 16 bytes a chunk: u32 first sector (from the movie's start), u16 sectors,
        u16 pictures, u32 first picture, u32 sound words per channel
    ..  field table, 4 bytes a picture: u16 even field, u16 odd field: the field record's
        offset inside its chunk in 32-bit units
  chunks, each one READ of at most 128 sectors (one player bank):
    left sound (words), right sound (words), then the field records (RAINBOW streams,
    4-byte aligned), zero padded to a sector.
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import FIRST_COMPLETED, ProcessPoolExecutor, wait
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
TOOLKIT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import rainbow_codec as codec                      # noqa: E402
from rainbow_decode import decode_stream, to_rgb   # noqa: E402

MAGIC = b'RMV1'
SECTOR = 2048
MAX_CHUNK_SECTORS = 128          # one player bank: 128K words (rainbow_player.c RB_BANK_SECTORS)
RING_WORDS = 0x8000 - 1024       # the player's ADPCM ring (RB_RING_WORDS) less a margin: 3 chunks of sound
MAX_STRIP = 2048                 # bytes; FE_game's console page 9 decoded a 5 KB strip in time
FIELDS_PER_PICTURE = 4
PICTURE_RATE = '30000/2002'      # 59.94 fields a second / 4
RATE_HZ = {0: 31468.5, 1: 15734.25}
SAMPLES_PER_FIELD = {0: 525.0, 1: 262.5}
WIDTH, HEIGHT = 256, 480
BLURS = (0.0, 0.7, 1.0, 1.4, 2.0, 2.8, 4.0)


# ---------------------------------------------------------------------------------- input

def probe(path):
    """(has_audio, duration seconds or None) of the input"""
    out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'stream=codec_type:format=duration',
                          '-of', 'json', str(path)], check=True, stdout=subprocess.PIPE).stdout
    info = json.loads(out)
    has_audio = any(s.get('codec_type') == 'audio' for s in info.get('streams', []))
    try:
        duration = float(info['format']['duration'])
    except (KeyError, ValueError, TypeError):
        duration = None
    return has_audio, duration


def video_filter(fit):
    """ffmpeg filter: the source in a 4:3 frame, as 256x480 pixels at 14.985 pictures a second"""
    square = 'scale=iw*sar:ih,setsar=1'                 # anamorphic sources to square pixels first
    if fit == 'stretch':
        frame = 'scale=640:480:flags=lanczos'
    elif fit == 'crop':
        frame = 'scale=640:480:force_original_aspect_ratio=increase:flags=lanczos,crop=640:480'
    else:
        frame = ('scale=640:480:force_original_aspect_ratio=decrease:flags=lanczos,'
                 'pad=640:480:(ow-iw)/2:(oh-ih)/2:black')
    return '%s,fps=%s,%s,scale=%d:%d:flags=lanczos' % (square, PICTURE_RATE, frame, WIDTH, HEIGHT)


def pictures(path, fit, max_seconds):
    """yields 480x256 RGB pictures, decoded by ffmpeg as a stream (a long movie is never all in memory)"""
    cmd = ['ffmpeg', '-v', 'error', '-i', str(path)]
    if max_seconds:
        cmd += ['-t', str(max_seconds)]
    cmd += ['-map', '0:v:0', '-vf', video_filter(fit), '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-']
    size = WIDTH * HEIGHT * 3
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as proc:
        while True:
            raw = proc.stdout.read(size)
            if len(raw) < size:
                break
            yield np.frombuffer(raw, np.uint8).reshape(HEIGHT, WIDTH, 3)
    if proc.returncode:
        raise SystemExit('rainbow_movie: ffmpeg failed on %s' % path)


def adpcm_encoder(explicit):
    """the king-adpcm-enc host tool: --adpcm-enc, toolchain/bin, or compiled here from king_adpcm_enc.c"""
    if explicit:
        return explicit
    installed = TOOLKIT / 'toolchain' / 'bin' / 'king-adpcm-enc'
    if installed.exists():
        return str(installed)
    cache = Path(tempfile.gettempdir()) / ('king-adpcm-enc-%d' % os.getuid())
    source = HERE / 'king_adpcm_enc.c'
    if not cache.exists() or cache.stat().st_mtime < source.stat().st_mtime:
        cc = os.environ.get('CC_HOST') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            raise SystemExit('rainbow_movie: no host C compiler for king_adpcm_enc.c (or pass --adpcm-enc)')
        subprocess.run([cc, '-O2', '-o', str(cache), str(source)], check=True)
    return str(cache)


def sound(path, rate_code, samples, gain_db, max_seconds, encoder):
    """-> (left bytes, right bytes) of KING ADPCM, exactly `samples` long each"""
    out_hz = int(round(RATE_HZ[rate_code]))   # 31469 for 31468.5: 16 ppm, 10 ms in ten minutes
    cmd = ['ffmpeg', '-v', 'error', '-i', str(path)]
    if max_seconds:
        cmd += ['-t', str(max_seconds)]
    filters = 'aresample=resampler=soxr'
    if gain_db:
        filters += ',volume=%.2fdB' % gain_db
    cmd += ['-map', '0:a:0', '-ac', '2', '-af', filters, '-ar', str(out_hz), '-f', 's16le', '-']
    pcm = subprocess.run(cmd, check=True, stdout=subprocess.PIPE).stdout
    stereo = np.frombuffer(pcm, np.int16).reshape(-1, 2)
    if len(stereo) < samples:
        stereo = np.concatenate([stereo, np.zeros((samples - len(stereo), 2), np.int16)])
    stereo = stereo[:samples]
    channels = []
    for c in range(2):
        coded = subprocess.run([encoder, str(rate_code)], input=np.ascontiguousarray(stereo[:, c]).tobytes(),
                               check=True, stdout=subprocess.PIPE).stdout
        channels.append(coded[:samples // 2])   # 4 samples a 16-bit word: samples / 2 bytes
    return channels


# ---------------------------------------------------------------------------------- video

def encode_chunk(job):
    """One chunk's fields at one scale: the finest whose total fits the budget. When none does
    (very fine detail), the fields are softened, more each time, and the search repeated."""
    from PIL import Image, ImageFilter
    fields, budget = job
    for blur in BLURS:
        if blur:
            source = [np.asarray(Image.fromarray(f).filter(ImageFilter.GaussianBlur(blur))) for f in fields]
        else:
            source = fields
        prepared = [codec.prepare_image(f) for f in source]
        cache = {}

        def at(k, s):
            key = (k, s)
            if key not in cache:
                try:
                    stream = codec.encode_prepared(prepared[k], s)
                    spans = codec.analyze_stream(stream, 15)
                    cache[key] = None if max(spans) > MAX_STRIP else stream
                except ValueError:
                    cache[key] = None
            return cache[key]

        def field(k, s):
            for t in range(s, 16):
                stream = at(k, t)
                if stream is not None:
                    return stream, t
            return None, 16

        for s in range(16):
            got = [field(k, s) for k in range(len(fields))]
            if any(stream is None for stream, _ in got):
                continue
            if sum((len(stream) + 3) & ~3 for stream, _ in got) <= budget:
                for stream, _ in got:
                    decode_stream(stream, 240)   # strict: framing and the entropy of all 16 columns
                return s, [stream for stream, _ in got], [t for _, t in got], blur
    raise ValueError('chunk does not fit %d bytes even softened by %.1f' % (budget, BLURS[-1]))


def chunk_size(sectors, with_sound, rate_code):
    """pictures a chunk: video budget + both channels' sound + record alignment in one bank, and
    three chunks of sound in the player's ADPCM ring"""
    words_per_picture = SAMPLES_PER_FIELD[rate_code] * FIELDS_PER_PICTURE / 4 if with_sound else 0
    per_picture = sectors * SECTOR + 4 * words_per_picture + 8
    fit = int((MAX_CHUNK_SECTORS * SECTOR - SECTOR) // per_picture)   # a sector of slack for padding
    if with_sound:
        fit = min(fit, int(RING_WORDS // (3 * words_per_picture)))
    return fit


# ---------------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('input', help='video file (anything ffmpeg reads: mp4, mkv, ...)')
    ap.add_argument('out', help='movie file (.rmv)')
    ap.add_argument('--sectors', type=float, default=8.0, help='video sectors a picture, both fields (8: the most that streams)')
    ap.add_argument('--chunk', type=int, default=0, help='pictures a chunk (one disc read); 0: the most that fit')
    ap.add_argument('--fit', choices=('contain', 'stretch', 'crop'), default='contain',
                    help='into the 4:3 frame: letterbox (default), fill, or cut the sides')
    ap.add_argument('--rate', type=int, default=0, choices=(0, 1), help='ADPCM rate code: 0 = 31468.5 Hz, 1 = half')
    ap.add_argument('--no-audio', action='store_true')
    ap.add_argument('--gain-db', type=float, default=0.0, help='sound level change before coding')
    ap.add_argument('--max-seconds', type=float, default=0.0, help='encode only the start (tests)')
    ap.add_argument('--adpcm-enc', help='king-adpcm-enc host tool (default: toolchain/bin, or built from king_adpcm_enc.c)')
    ap.add_argument('--jobs', type=int, default=os.cpu_count())
    ap.add_argument('--preview', help='PNG contact sheet of five pictures, host-decoded')
    ap.add_argument('--report', help='JSON report: per chunk scale, softening, sizes')
    ap.add_argument('--header', help='C header with the movie\'s figures')
    a = ap.parse_args()

    has_audio, _duration = probe(a.input)
    with_sound = has_audio and not a.no_audio
    fit = chunk_size(a.sectors, with_sound, a.rate)
    if a.chunk:
        if a.chunk > fit:
            sys.exit('rainbow_movie: --chunk %d does not fit (at most %d pictures at %.2f sectors a picture)' % (a.chunk, fit, a.sectors))
        fit = a.chunk
    if fit < 1:
        sys.exit('rainbow_movie: --sectors %.2f does not fit a chunk' % a.sectors)
    budget_picture = int(a.sectors * SECTOR)

    # Pictures stream in; each full chunk goes to the encoder pool as soon as it is read, with at
    # most two chunks a worker waiting (a long movie is never all in memory).
    chunks, futures, batch, npic = [], [], [], 0
    workers = max(1, a.jobs)

    def submit(pool, batch):
        nonlocal npic
        pending = [f for f in futures if not f.done()]
        if len(pending) >= 2 * workers:
            wait(pending, return_when=FIRST_COMPLETED)
        chunks.append((npic, len(batch)))
        futures.append(pool.submit(encode_chunk, ([p[r::2] for p in batch for r in (0, 1)], budget_picture * len(batch))))
        npic += len(batch)

    with ProcessPoolExecutor(max_workers=workers) as pool:
        for picture in pictures(a.input, a.fit, a.max_seconds):
            batch.append(picture)
            if len(batch) == fit:
                submit(pool, batch)
                batch = []
        if batch:
            submit(pool, batch)
        if not npic:
            sys.exit('rainbow_movie: no pictures decoded from %s' % a.input)
        encoded = [f.result() for f in futures]

    samples_per_picture = SAMPLES_PER_FIELD[a.rate] * FIELDS_PER_PICTURE
    snd = None
    if with_sound:
        snd = sound(a.input, a.rate, int(round(npic * samples_per_picture)) & ~3, a.gain_db, a.max_seconds,
                    adpcm_encoder(a.adpcm_enc))

    # Layout: header, then every chunk on its own sectors.
    header_bytes = 24 + 16 * len(chunks) + 4 * npic
    header_sectors = (header_bytes + SECTOR - 1) // SECTOR
    body, table, field_table = bytearray(), bytearray(), bytearray()
    slot = 0
    sector = header_sectors
    seconds = npic * FIELDS_PER_PICTURE * 1001 / 60000.0
    rep = dict(input=str(a.input), pictures=npic, chunks=len(chunks), chunk_pictures=fit, seconds=seconds,
               sectors_per_picture_budget=a.sectors, sound=snd is not None, rate_code=a.rate if snd else None,
               fit=a.fit, chunk_list=[])
    for (first, count), (scale, streams, scales, blur) in zip(chunks, encoded):
        if snd:
            w0 = int(round(first * samples_per_picture)) // 4
            w1 = min(int(round((first + count) * samples_per_picture)) // 4, len(snd[0]) // 2)
            sound_words = w1 - w0
            blob = bytearray(snd[0][2 * w0:2 * w1] + snd[1][2 * w0:2 * w1])
        else:
            sound_words, blob = 0, bytearray()
        slot = max(slot, sound_words)
        offsets = []
        for stream in streams:
            while len(blob) & 3:
                blob.append(0)
            offsets.append(len(blob) // 4)
            blob += stream
        if offsets and offsets[-1] > 0xFFFF:
            sys.exit('rainbow_movie: chunk at picture %d too large for the field table' % first)
        blob += b'\0' * (-len(blob) % SECTOR)
        nsec = len(blob) // SECTOR
        if nsec > MAX_CHUNK_SECTORS:
            sys.exit('rainbow_movie: chunk at picture %d is %d sectors (> %d): lower --chunk or --sectors' % (first, nsec, MAX_CHUNK_SECTORS))
        if snd and 3 * sound_words > RING_WORDS:
            sys.exit('rainbow_movie: chunk at picture %d has %d sound words a channel: three do not fit the ring' % (first, sound_words))
        table += struct.pack('<IHHII', sector, nsec, count, first, sound_words)
        for k in range(count):
            field_table += struct.pack('<HH', offsets[2 * k], offsets[2 * k + 1])
        body += blob
        sector += nsec
        video = sum(len(s) for s in streams)
        rep['chunk_list'].append(dict(first=first, pictures=count, sectors=nsec, scale=scale, blur=blur,
                                      coarser_fields=sum(1 for t in scales if t != scale),
                                      video_bytes=video, sound_words=sound_words))
    head = struct.pack('<4sIIHHII', MAGIC, npic, len(chunks), header_sectors,
                       0xFFFF if snd is None else a.rate, slot, budget_picture) + table + field_table
    head += b'\0' * (header_sectors * SECTOR - len(head))
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    with open(a.out, 'wb') as f:
        f.write(head + body)

    total = header_sectors + sum(c['sectors'] for c in rep['chunk_list'])
    rep.update(sectors=total, header_sectors=header_sectors, slot_words=slot,
               sectors_per_second=total / max(seconds, 1e-9),
               video_bytes_per_picture=sum(c['video_bytes'] for c in rep['chunk_list']) / npic,
               scales=[c['scale'] for c in rep['chunk_list']])
    rep['softened_chunks'] = sum(1 for c in rep['chunk_list'] if c['blur'])
    print('%s: %d pictures (%.1f s), %d chunks of %d, %d sectors (%.1f a second), video %.0f bytes a picture, '
          'scales %d..%d, %d chunks softened, sound %s'
          % (a.out, npic, seconds, len(chunks), fit, total, rep['sectors_per_second'], rep['video_bytes_per_picture'],
             min(rep['scales']), max(rep['scales']), rep['softened_chunks'], 'yes' if snd else 'no'))
    if a.report:
        with open(a.report, 'w') as f:
            json.dump(rep, f, indent=1)
    if a.header:
        guard = 'RAINBOW_MOVIE_' + ''.join(c.upper() if c.isalnum() else '_' for c in Path(a.out).stem) + '_H'
        with open(a.header, 'w') as f:
            f.write('/* generated by tools/rainbow/rainbow_movie.py from %s */\n' % Path(a.input).name)
            f.write('#ifndef %s\n#define %s\n' % (guard, guard))
            f.write('#define MOVIE_PICTURES        %du\n' % npic)
            f.write('#define MOVIE_FIELDS          %du\n' % (npic * FIELDS_PER_PICTURE))
            f.write('#define MOVIE_SECTORS         %du\n' % total)
            f.write('#define MOVIE_HAS_SOUND       %d\n' % (1 if snd else 0))
            f.write('#endif\n')
    if a.preview:
        from PIL import Image
        picks = sorted(set([0, npic // 4, npic // 2, 3 * npic // 4, npic - 1]))
        sheet = Image.new('RGB', (WIDTH * len(picks), HEIGHT))
        for i, p in enumerate(picks):
            ci = p // fit
            k = p - chunks[ci][0]
            rows = [np.clip(to_rgb(*decode_stream(encoded[ci][1][2 * k + r], 240)), 0, 255).astype(np.uint8) for r in (0, 1)]
            pic = np.zeros((HEIGHT, WIDTH, 3), np.uint8)
            pic[0::2], pic[1::2] = rows[0], rows[1]
            sheet.paste(Image.fromarray(pic), (WIDTH * i, 0))
        sheet.save(a.preview)


if __name__ == '__main__':
    main()
