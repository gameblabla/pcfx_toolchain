#!/usr/bin/env node
/**
 * Sub-pixel bilinear region shifter/warper operating on raw 8-bit RGB files.
 * Generalized from /tmp/c21.mjs (warp + contour-tracking ink guard) and
 * /tmp/c20move.cpp (linear-background-subtraction residual shift).
 *
 * Usage:
 *   magick in.png -depth 8 rgb:/tmp/in.rgb
 *   node region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
 *     --w 1280 --h 1600 --box 390,1112,151,122 --dx 34 --dy 0 --feather 10
 *   node region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
 *     --w 1280 --h 800 --box 429,775,24,25 --dx 12 --feather 5 --mode residual
 *   node region_shift.mjs /tmp/in.rgb /tmp/out.rgb \
 *     --w 1280 --h 1600 --box 390,1112,151,122 --dx 34 --track-ink 380,1125,0.814
 *   magick -size 1280x1600 -depth 8 rgb:/tmp/out.rgb out.png
 */
import fs from 'node:fs';

function parseArgs(argv) {
  const args = { _: [], feather: 10, dx: 0, dy: 0, mode: 'warp', 'ink-pad': 2, 'ink-search': 6 };
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    if (k.startsWith('--')) {
      const name = k.slice(2);
      args[name] = argv[++i];
    } else {
      args._.push(k);
    }
  }
  return args;
}

const args = parseArgs(process.argv.slice(2));
if (args._.length < 2 || !args.w || !args.h || !args.box) {
  console.error('Usage: region_shift.mjs <in.rgb> <out.rgb> --w W --h H --box X,Y,BW,BH [--dx N] [--dy N] [--feather N] [--mode warp|residual] [--track-ink X0,Y0,SLOPE] [--ink-search 6] [--ink-pad 2]');
  process.exit(1);
}

const W = Number(args.w);
const H = Number(args.h);
const [bx, by, bw, bh] = args.box.split(',').map(Number);
const dx = Number(args.dx);
const dy = Number(args.dy);
const feather = Math.max(1, Number(args.feather));
const mode = args.mode || 'warp';
const inkSearch = Math.max(1, Number(args['ink-search']));
const inkPad = Number(args['ink-pad']);
const trackInk = args['track-ink'] ? args['track-ink'].split(',').map(Number) : null;

const src = fs.readFileSync(args._[0]);
const expected = W * H * 3;
if (src.length !== expected) {
  console.error(`Expected ${expected} bytes (${W}x${H}x3), got ${src.length}`);
  process.exit(1);
}
const dst = Buffer.from(src);

const clampByte = (v) => Math.max(0, Math.min(255, Math.round(v)));
const smooth = (t) => (t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t));
const idx = (x, y) => 3 * (W * y + x);
const sample = (x, y, c) => {
  const cx = Math.max(0, Math.min(W - 1.001, x));
  const cy = Math.max(0, Math.min(H - 1.001, y));
  const x0 = Math.floor(cx);
  const y0 = Math.floor(cy);
  const u = cx - x0;
  const v = cy - y0;
  const i00 = idx(x0, y0) + c;
  const i10 = idx(x0 + 1, y0) + c;
  const i01 = idx(x0, y0 + 1) + c;
  const i11 = idx(x0 + 1, y0 + 1) + c;
  return (src[i00] * (1 - u) + src[i10] * u) * (1 - v) +
         (src[i01] * (1 - u) + src[i11] * u) * v;
};

if (mode === 'residual') {
  // Linear-background-subtraction residual shift (from c20move.cpp):
  // extracts d = w * (orig - base(x)), subtracts from source, adds at destination.
  const xL = Math.max(0, bx - 1);
  const xR = Math.min(W - 1, bx + bw);
  const idxi = Math.round(dx);
  const idyi = Math.round(dy);
  for (let y = by; y < Math.min(H, by + bh); y++) {
    const wy = smooth((y - by) / feather) * smooth((by + bh - 1 - y) / feather);
    for (let x = bx; x < Math.min(W, bx + bw); x++) {
      const wx = smooth((x - bx) / feather) * smooth((bx + bw - 1 - x) / feather);
      const w = wx * wy;
      const tx = x + idxi;
      const ty = y + idyi;
      if (tx < 0 || tx >= W || ty < 0 || ty >= H) continue;
      for (let c = 0; c < 3; c++) {
        const bL = src[idx(xL, y) + c];
        const bR = src[idx(xR, y) + c];
        const base = bL + (bR - bL) * (x - xL) / Math.max(1, xR - xL);
        const si = idx(x, y) + c;
        const ti = idx(tx, ty) + c;
        const d = w * (src[si] - base);
        dst[si] = clampByte(dst[si] - d);
        dst[ti] = clampByte(dst[ti] + d);
      }
    }
  }
} else {
  for (let y = by; y < Math.min(H, by + bh); y++) {
    const wy = smooth((y - by) / feather) * smooth((by + bh - 1 - y) / feather);
    let line = null;
    if (trackInk && trackInk.length === 3) {
      const [ix0, iy0, slope] = trackInk;
      const expectedX = Math.round(ix0 + slope * (y - iy0));
      let minR = 256;
      for (let sx = Math.max(0, expectedX - inkSearch); sx <= Math.min(W - 1, expectedX + inkSearch); sx++) {
        const v = src[idx(sx, y)];
        if (v < minR) {
          minR = v;
          line = sx;
        }
      }
    }
    for (let x = bx; x < Math.min(W, bx + bw); x++) {
      let w = wy * smooth((x - bx) / feather) * smooth((bx + bw - 1 - x) / feather);
      if (line !== null) {
        w *= smooth((x - line - inkPad) / 3);
      }
      const sx = x - dx * w;
      const sy = y - dy * w;
      for (let c = 0; c < 3; c++) {
        const i = idx(x, y) + c;
        dst[i] = Math.round(src[i] * (1 - w) + sample(sx, sy, c) * w);
      }
    }
  }
}

fs.writeFileSync(args._[1], dst);
console.log(`Shifted box ${bx},${by},${bw},${bh} by (${dx},${dy}) mode=${mode} feather=${feather}${trackInk ? ` track-ink=${trackInk.join(',')}` : ''} -> ${args._[1]}`);
