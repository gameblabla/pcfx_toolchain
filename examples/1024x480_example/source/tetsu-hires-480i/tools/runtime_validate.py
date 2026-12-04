#!/usr/bin/env python3
"""PC-FX 480i experimental disc BIOS-driven headless runtime regression.

Requires the user's own legally obtained BIOS. The BIOS is never copied to output.
Measures emulator-rendered digital samples only, not analog resolution.
"""
import argparse
import json
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image


def mse(x, y):
    return float(np.mean((x.astype(np.float32) - y.astype(np.float32)) ** 2))


def load_rgb(path):
    return np.asarray(Image.open(path).convert('RGB'))


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bios', required=True, type=Path)
    parser.add_argument('--emulator', required=True, type=Path)
    parser.add_argument('--cue', type=Path, default=root/'build/tetsu_hires_480i.cue')
    parser.add_argument('--out', type=Path, default=root/'build/runtime')
    parser.add_argument('--frames', type=int, default=2400)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    args.bios = args.bios.resolve()
    args.emulator = args.emulator.resolve()
    args.cue = args.cue.resolve()
    assert args.bios.is_file() and args.emulator.is_file() and args.cue.is_file()
    assert args.frames >= 600

    commands = args.out/'disable_overlay.txt'
    commands.write_text(f'{args.frames-200} A\n{args.frames-150} NONE\n')
    paths = [args.out/'mixed.png', args.out/'king_only.png']
    for i, screenshot in enumerate(paths):
        cmd = [str(args.emulator), '--bios-dir', str(args.bios),
               '--save-dir', str(args.out/'saves'), '--pcfx',
               '--frames', str(args.frames), '--screenshot', str(screenshot)]
        if i == 1:
            cmd += ['--commands', str(commands)]
        cmd += [str(args.cue)]
        log = subprocess.run(cmd, capture_output=True, text=True, check=True)
        (args.out/('mixed.log' if i == 0 else 'king_only.log')).write_text(log.stdout + log.stderr)

    mixed, king, target = [load_rgb(x) for x in [
        *paths, root/'build/source_resampled_1024x480.png']]
    assert mixed.shape == king.shape == target.shape == (480,1024,3)
    metrics = {
        'image_size': '1024x480',
        'king_only_rgb_mse': mse(king,target),
        'mixed_rgb_mse': mse(mixed,target),
        'mixed_vs_king_changed_pixel_fraction': float(np.mean(np.max(np.abs(mixed.astype(int)-king.astype(int)),axis=2)>8)),
        'improvement_fraction': 1 - mse(mixed,target)/mse(king,target),
        'mean_even_odd_scanline_difference': float(np.mean(np.abs(mixed[0::2].astype(float)-mixed[1::2].astype(float)))),
        'identical_even_odd_scanline_pairs': int(np.sum(np.all(mixed[0::2]==mixed[1::2],axis=(1,2)))),
        'note': 'Digital emulator output only. No measured analog bandwidth or physical horizontal resolution.'
    }
    (args.out/'results.json').write_text(json.dumps(metrics,indent=2)+'\n')
    print(json.dumps(metrics,indent=2))
    assert metrics['improvement_fraction'] > 0.0
    assert metrics['mixed_vs_king_changed_pixel_fraction'] > .03
    assert metrics['identical_even_odd_scanline_pairs'] == 0
    print('PASS: BIOS booted; foreground improves image; both field parities contain distinct scanlines.')


if __name__ == '__main__':
    main()
