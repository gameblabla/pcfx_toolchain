#!/usr/bin/env python3
"""pcfx-fx.py: a PC-FX project's check loop in one command, one line per scene (generalised from FE_game's pcfx/tools/fx.py).

  pcfx-fx.py check [SEL]       build the discs SEL needs, run every scene headless in parallel, one line per scene against the baseline (exit 1 on DIFF)
  pcfx-fx.py bless [SEL]       the last results become the baseline
  pcfx-fx.py look NAME         base | now | changed pixels, cropped to the change: out/fx/look/NAME.png
  pcfx-fx.py anim NAME         per-field hashes against the baseline: where the picture sequences part
  pcfx-fx.py shot NAME FIELD   the current disc's picture at FIELD
  pcfx-fx.py ram NAME SYM [N]  N words of a C global from the scene's last RAM dump (needs `set map`)
  pcfx-fx.py build [SEL] | list
SEL: all (default), bench (scenes with bench=), vis (the others), or names separated by spaces/commas.

Catalog (default ./fx.txt, or FX_CATALOG=...), paths relative to the catalog's directory:
  set build   make cd               command that builds a disc (a disc's extra words are appended: make variables such as BUILD=b_bench XFLAGS=-DBENCH)
  set map     build/game.map        linker map for bench= and ram (a disc may override: map=...)
  set emu     pcfx-headless         emulator (env EMU overrides)
  set emuargs --horizontal auto     extra emulator arguments for every run
  set out     out/fx                results directory
  disc  NAME CUE [map=MAP] [MAKE ARGS...]
  scene NAME DISC FIELDS [pad=FILE] [bench=SYM[+WORD]] [check=SYM[+WORD]] [pictures=N] [rect=X,Y,W,H]
bench=: the scene's number (lower is better, e.g. fields for N pictures) is the u32 at SYM (+WORD words) in the final RAM dump.
check=: a u32 the program computes (e.g. a checksum of every picture it drew) that must equal the baseline's.
pictures=N: also print N pictures per second from it. rect=: hash only this display crop (exclude a HUD or a frame counter).

Any video mode works: the emulator sizes its screenshot and per-field hash to the mode (256x240, 256x480 interlaced, 341/320 wide,
1024x480 mixed). A size change between base and now is reported as "pic DIFF size". Interlaced modes are compared field by field,
so a swapped field order shows as "fields DIFF" even when the final picture matches. Never opens a window or plays sound.
"""
import glob, hashlib, json, os, re, shlex, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

CAT = os.path.abspath(os.environ.get('FX_CATALOG', 'fx.txt'))
ROOT = os.path.dirname(CAT)
CFG = {'build': 'make', 'map': None, 'emu': 'pcfx-headless', 'emuargs': '', 'out': 'out/fx'}


def die(msg):
    print(msg, file=sys.stderr)
    sys.exit(2)


def rp(p):
    return p if os.path.isabs(p) else os.path.join(ROOT, p)


def catalog():
    if not os.path.exists(CAT):
        die('no catalog %s (see the header of %s)' % (CAT, __file__))
    discs, scenes = {}, {}
    for n, line in enumerate(open(CAT), 1):
        w = shlex.split(line.split('#', 1)[0])
        if not w:
            continue
        if w[0] == 'set' and len(w) >= 2:
            CFG[w[1]] = ' '.join(w[2:])
        elif w[0] == 'disc' and len(w) >= 3:
            d = {'name': w[1], 'cue': rp(w[2]), 'map': None, 'args': []}
            for x in w[3:]:
                if x.startswith('map='):
                    d['map'] = rp(x[4:])
                else:
                    d['args'].append(x)
            discs[w[1]] = d
        elif w[0] == 'scene' and len(w) >= 4:
            s = {'name': w[1], 'disc': w[2], 'frames': int(w[3]), 'pad': None, 'bench': None, 'pictures': None, 'rect': None, 'check': None}
            for kv in w[4:]:
                k, _, v = kv.partition('=')
                if k == 'pad':
                    s['pad'] = rp(v)
                elif k == 'bench':
                    sym, _, off = v.partition('+')
                    s['bench'] = (sym, int(off or 0))
                elif k == 'check':
                    sym, _, off = v.partition('+')
                    s['check'] = (sym, int(off or 0))
                elif k == 'pictures':
                    s['pictures'] = int(v)
                elif k == 'rect':
                    s['rect'] = v
                else:
                    die('%s:%d: unknown key %s' % (CAT, n, k))
            scenes[w[1]] = s
        else:
            die('%s:%d: cannot read: %s' % (CAT, n, line.strip()))
    for s in scenes.values():
        if s['disc'] not in discs:
            die('scene %s: no disc %s' % (s['name'], s['disc']))
    return discs, scenes


def out(*p):
    return os.path.join(rp(CFG['out']), *p)


def emu():
    return os.environ.get('EMU', CFG['emu'])


def emu_id():
    e = shutil.which(emu()) or emu()
    try:
        return '%s@%d' % (e, int(os.path.getmtime(e)))
    except OSError:
        die('no emulator %s' % e)


def select(scenes, args):
    sel = [x for a in args for x in a.split(',') if x] or ['all']
    if sel == ['all']:
        return list(scenes.values())
    if sel == ['bench']:
        return [s for s in scenes.values() if s['bench']]
    if sel == ['vis']:
        return [s for s in scenes.values() if not s['bench']]
    for x in sel:
        if x not in scenes:
            die('no scene %s (pcfx-fx.py list)' % x)
    return [scenes[x] for x in sel]


def build(discs, sel):
    for name in sorted({s['disc'] for s in sel}):
        d = discs[name]
        os.makedirs(out('log'), exist_ok=True)
        log = out('log', 'build_%s.log' % name)
        cmd = shlex.split(CFG['build']) + d['args']
        r = subprocess.run(cmd, cwd=ROOT, stdout=open(log, 'w'), stderr=subprocess.STDOUT)
        if r.returncode != 0 or not os.path.exists(d['cue']):
            lines = open(log, errors='replace').read().splitlines()
            err = [l for l in lines if re.search(r'error|Error|\*\*\*', l)][:15] or lines[-15:]
            print('build %s FAILED (%s)\n  ' % (name, os.path.relpath(log, ROOT)) + '\n  '.join(err))
            sys.exit(2)
        m = d['map'] or (rp(CFG['map']) if CFG['map'] else None)
        if m and os.path.exists(m):
            os.makedirs(out('discs', name), exist_ok=True)
            shutil.copy2(m, out('discs', name, 'boot.map'))   # (the map that matches this disc's RAM dump)


def symbol(mapfile, sym):
    for line in open(mapfile, errors='replace'):
        w = line.split()
        if len(w) >= 2 and w[-1] in (sym, '_' + sym) and re.match(r'^(0x)?[0-9a-fA-F]+$', w[0]):
            return int(w[0], 16)
    die('%s: no symbol %s' % (mapfile, sym))


def ram_words(ramfile, addr, n):
    data = open(ramfile, 'rb').read()
    a = addr & 0x1FFFFF
    return list(struct.unpack_from('<%dI' % n, data, a))


def emu_run(cue, s, frames, rundir, extra=()):
    saves = os.path.join(rundir, 'saves_' + s['name'])
    shutil.rmtree(saves, ignore_errors=True)
    os.makedirs(saves)
    cmd = [emu(), '--pcfx', '--frames', str(frames), '--save-dir', saves] + shlex.split(CFG['emuargs']) + list(extra)
    if s['pad']:
        cmd += ['--commands', s['pad']]
    if s['rect']:
        cmd += ['--frame-csv-rect', s['rect']]
    r = subprocess.run(cmd + [cue], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('%s: emulator failed: %s' % (s['name'], (r.stdout + r.stderr).strip()[-400:]))


def frame_hashes(csv):
    rows = [l.split(',') for l in open(csv).read().splitlines()[1:]]
    return [r[4] for r in rows if len(r) >= 5], {(r[1], r[2]) for r in rows if len(r) >= 5}


def pictures(h):
    o = []
    for x in h:
        if not o or o[-1] != x:
            o.append(x)
    return o


def run_scene(s, discs):
    d, n, now = discs[s['disc']], s['name'], out('now')
    os.makedirs(now, exist_ok=True)
    for f in glob.glob(os.path.join(now, n + '.*')):
        os.remove(f)
    png, csv, ram = (os.path.join(now, n + e) for e in ('.png', '.csv', '.ram'))
    emu_run(d['cue'], s, s['frames'], now, ['--screenshot', png, '--frame-csv', csv, '--dump', 'ram', ram])
    h, sizes = frame_hashes(csv)
    from PIL import Image
    res = {'name': n, 'emu': emu_id(), 'png': hashlib.sha1(open(png, 'rb').read()).hexdigest()[:16], 'size': list(Image.open(png).size),
           'modes': sorted('%sx%s' % m for m in sizes), 'pictures': len(pictures(h)),
           'seq': hashlib.sha1(' '.join(h).encode()).hexdigest()[:16], 'pics': hashlib.sha1(' '.join(pictures(h)).encode()).hexdigest()[:16]}
    for key in ('bench', 'check'):
        if s[key]:
            m = out('discs', d['name'], 'boot.map')
            if not os.path.exists(m):
                die('scene %s: %s= needs a map (set map / disc map=)' % (n, key))
            res[key] = ram_words(ram, symbol(m, s[key][0]) + 4 * s[key][1], 1)[0]
    json.dump(res, open(os.path.join(now, n + '.json'), 'w'))
    return res


def load(kind, n):
    try:
        return json.load(open(out(kind, n + '.json')))
    except (OSError, ValueError):
        return None


def pixdiff(a, b):
    from PIL import Image
    import numpy as np
    x = np.asarray(Image.open(a).convert('RGB')).astype(int)
    y = np.asarray(Image.open(b).convert('RGB')).astype(int)
    if x.shape != y.shape:
        return None, None
    m = (x != y).any(axis=2)
    if not m.any():
        return 0, None
    ys, xs = np.nonzero(m)
    return int(m.sum()), (int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1)


def compare(s, r, b):
    n = r['name']
    line = '%-9s %dx%d' % (n, r['size'][0], r['size'][1])
    if 'bench' in r:
        f = r['bench']
        line += ' %6d' % f
        if s['pictures'] and f:
            line += ' %6.2f pic/s' % (s['pictures'] * 59.94 / f)
        if b and b.get('bench'):
            line += '  base %6d %+6.1f%%' % (b['bench'], 100.0 * (f - b['bench']) / b['bench'])
    if not b:
        return line + '  (no baseline: pcfx-fx.py bless %s)' % n, False
    changed = False
    if b.get('emu') != r['emu']:
        line += '  [base from another emulator]'
    if r['png'] == b['png']:
        line += '  pic same'
    else:
        px, box = pixdiff(out('base', n + '.png'), out('now', n + '.png'))
        if px is None:
            line += '  pic DIFF size %s -> %s' % ('x'.join(map(str, b.get('size', '?'))), 'x'.join(map(str, r['size'])))
        else:
            line += '  pic DIFF %spx%s' % (px, ' in %d,%d-%d,%d' % box if box else '')
        changed = True
    if r['seq'] == b['seq']:
        line += '  fields same'
    elif r['pics'] == b['pics']:
        line += '  fields: same pictures, other timing'
    else:
        line += '  fields DIFF (%d pictures, base %d: pcfx-fx.py anim %s)' % (r['pictures'], b['pictures'], n)
        changed = True
    if 'check' in r:
        if r['check'] == b.get('check'):
            line += '  check same'
        else:
            line += '  check DIFF %08x (base %08x)' % (r['check'], b.get('check') or 0)
            changed = True
    if b.get('modes') and b['modes'] != r['modes']:
        line += '  modes %s -> %s' % (','.join(b['modes']), ','.join(r['modes']))
    return line, changed


def pool(fn, items):
    j = int(os.environ.get('J', os.cpu_count() or 4))
    with ThreadPoolExecutor(max_workers=j) as ex:
        return list(ex.map(fn, items))


def cmd_check(args):
    discs, scenes = catalog()
    sel = select(scenes, args)
    build(discs, sel)
    rs = pool(lambda s: run_scene(s, discs), sel)
    bad = False
    for s, r in zip(sel, rs):
        line, ch = compare(s, r, load('base', s['name']))
        print(line)
        bad |= ch
    sys.exit(1 if bad else 0)


def cmd_bless(args):
    _, scenes = catalog()
    os.makedirs(out('base'), exist_ok=True)
    for s in select(scenes, args):
        n = s['name']
        if not os.path.exists(out('now', n + '.json')):
            print('%-9s no result (check it first)' % n)
            continue
        for e in ('.json', '.png', '.csv'):
            if os.path.exists(out('now', n + e)):
                shutil.copy2(out('now', n + e), out('base', n + e))
        print('%-9s blessed' % n)


def sheet(a_png, b_png, o_png):
    from PIL import Image
    import numpy as np
    a = np.asarray(Image.open(a_png).convert('RGB'))
    b = np.asarray(Image.open(b_png).convert('RGB'))
    if a.shape != b.shape:
        die('the pictures have different sizes: %s %s' % (a.shape, b.shape))
    m = (a != b).any(axis=2)
    if not m.any():
        return 0
    ys, xs = np.nonzero(m)
    h, w = m.shape
    pad = 12
    x0, y0, x1, y1 = max(0, xs.min() - pad), max(0, ys.min() - pad), min(w, xs.max() + 1 + pad), min(h, ys.max() + 1 + pad)
    c = (b // 3).copy()
    c[m] = (255, 0, 0)
    tiles = [Image.fromarray(np.ascontiguousarray(t[y0:y1, x0:x1])) for t in (a, b, c)]
    tw, th = tiles[0].size
    k = 2 if tw <= 128 and th <= 160 else 1
    if tw > 400:                           # (1024-wide mixed mode: keep the sheet readable)
        k = 0.5
    tw, th = max(1, int(tw * k)), max(1, int(th * k))
    s = Image.new('RGB', (tw * 3 + 8, th), (40, 40, 40))
    for i, t in enumerate(tiles):
        s.paste(t.resize((tw, th), Image.NEAREST), (i * (tw + 4), 0))
    s.save(o_png)
    return int(m.sum())


def cmd_look(args):
    if not args:
        die('look NAME')
    n = args[0]
    os.makedirs(out('look'), exist_ok=True)
    o = out('look', n + '.png')
    px = sheet(out('base', n + '.png'), out('now', n + '.png'), o)
    print('%s: no change' % n if not px else '%s (%d px)' % (o, px))


def cmd_anim(args):
    n = args[0]
    a, _ = frame_hashes(out('base', n + '.csv'))
    b, _ = frame_hashes(out('now', n + '.csv'))
    diff = [i for i in range(min(len(a), len(b))) if a[i] != b[i]]
    pa, pb = pictures(a), pictures(b)
    k = next((i for i in range(min(len(pa), len(pb))) if pa[i] != pb[i]), None)
    print('%s: %d of %d fields differ%s; pictures %d / %d, first different picture %s' %
          (n, len(diff), min(len(a), len(b)), ' (first at field %d)' % diff[0] if diff else '', len(pa), len(pb), k))


def cmd_shot(args):
    discs, scenes = catalog()
    s, f = scenes[args[0]], int(args[1])
    build(discs, [s])
    d = out('shot')
    os.makedirs(d, exist_ok=True)
    o = os.path.join(d, '%s_%d.png' % (s['name'], f))
    emu_run(discs[s['disc']]['cue'], s, f, d, ['--screenshot', o])
    print(o)


def cmd_ram(args):
    discs, scenes = catalog()
    s = scenes[args[0]]
    n = int(args[2]) if len(args) > 2 else 1
    a = symbol(out('discs', s['disc'], 'boot.map'), args[1])
    print(' '.join('%08x' % w for w in ram_words(out('now', s['name'] + '.ram'), a, n)))


def cmd_list(args):
    discs, scenes = catalog()
    for d in discs.values():
        print('disc  %-9s %s %s' % (d['name'], os.path.relpath(d['cue'], ROOT), ' '.join(d['args'])))
    for s in scenes.values():
        print('scene %-9s %-8s %6d%s' % (s['name'], s['disc'], s['frames'], '  bench %s+%d' % s['bench'] if s['bench'] else ''))


def main():
    a = sys.argv[1:]
    if not a or a[0] in ('-h', '--help', 'help'):
        print(__doc__)
        return
    cmd = {'check': cmd_check, 'bless': cmd_bless, 'look': cmd_look, 'anim': cmd_anim, 'shot': cmd_shot, 'ram': cmd_ram, 'list': cmd_list,
           'build': lambda x: (lambda dc: build(dc[0], select(dc[1], x)))(catalog())}.get(a[0])
    if not cmd:
        die(__doc__)
    cmd(a[1:])


if __name__ == '__main__':
    main()
