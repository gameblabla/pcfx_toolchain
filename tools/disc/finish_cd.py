"""Finish pcfx-cdlink-large output once, after the last LBA link pass."""
import argparse
from pathlib import Path

from pcfx_master import GAP, MIN_TRACK, check, layout, mode1_raw, parse_cue


def finish(cue, sector_size):
    tracks, catalog = parse_cue(cue)
    if [t.mode for t in tracks] != ['AUDIO', 'MODE1/2048'] + ['AUDIO'] * (len(tracks) - 2):
        raise SystemExit('Expected audio, one cooked Mode 1 track, then optional audio')
    if len({t.file for t in tracks}) != len(tracks) or len(tracks) > 99:
        raise SystemExit('Use distinct track filenames and at most 99 tracks')
    lead, data = tracks[:2]
    if lead.end < MIN_TRACK:
        raise SystemExit('Track 1 must be at least four seconds before linking')
    for track, gap, body in layout(tracks):
        # FE_game mkdisc.py one_track: guard plus post-gap before music.
        padding = GAP * (1 + int(len(tracks) > 2)) if track.is_data else 0
        with track.file.open('ab') as out:
            out.write(bytes(max(padding, MIN_TRACK - body) * track.sector_bytes))

    if sector_size == 2352:
        # The embedded INDEX 00 starts immediately after the warning.
        lba = lead.end
        tmp = data.file.with_suffix('.bin.raw')
        with data.file.open('rb') as src, tmp.open('wb') as dst:
            while chunk := src.read(4096 * 2048):
                dst.write(mode1_raw(chunk, lba))
                lba += len(chunk) // 2048
        tmp.replace(data.file)
        cue.write_text(cue.read_text().replace('MODE1/2048', 'MODE1/2352'))
    for level, msg in check(*parse_cue(cue), quiet=True):
        if level != 'warn':
            raise SystemExit(msg)
        print(msg)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cue', type=Path)
    parser.add_argument('size', type=int, choices=(2048, 2352))
    args = parser.parse_args()
    finish(args.cue, args.size)
