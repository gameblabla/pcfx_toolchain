#!/usr/bin/env python3
"""Instruction-cache layout tool (from StarSoldier3D / FE_game; tools/icache/README.md) for direct-mapped caches (default: the 1 KB V810 icache of the PC-FX). General purpose: it needs only a link map of a
-ffunction-sections build and one or more instruction-fetch traces; nothing in it knows about a particular program.

  layout.py --in MAP:TRACE[:WEIGHT] [--in ...] -o OUT.ld [options]      place the hot code units (writes a linker-script fragment)
  layout.py MAP TRACE OUT.ld                                             same, one input (old command line)
  layout.py --eval --in MAP:TRACE [--in ...] [--check-ld OUT.ld]         exact cache simulation of the traces at the addresses in their maps (+ the
                                                                         emulator's own miss count when the trace carries it) and a check that every
                                                                         unit of the fragment really landed at its planned offset

MAP    GNU ld or ld.lld link map (-Map). Every function (and every .S kernel) must be its own input section (-ffunction-sections); a unit = one input section.
TRACE  fetch trace: uint32 per instruction-word fetch, bits 0..29 address, bits 30..31 the emulator's own verdict (0 hit, 1/2 miss), see tools/icache/mktrace.sh.
       Several --in pairs may come from DIFFERENT builds (e.g. one disc per game stage): units are matched by (object file, section name), the first --in
       is the target the fragment is made for. WEIGHT (default 1) says how much that trace counts.
OUT.ld fragment to INCLUDE inside the output .text, before `*(.text)`; it places the hot units at chosen offsets mod the cache size and fills the gaps with
       cold units (--no-fill disables that) so the layout costs no memory.

What makes the result trustworthy:
 * the simulation is exact for the model (checked against the emulator's own hit/miss bits with --eval) and lossless-compressed (layout_opt.c: periodic
   loops are folded with weights), so the whole trace is used instead of a prefix;
 * --validate trains on the first half of every trace and reports the gain on the second half: a layout that only wins on what it was trained on shows
   there. Train on several traces (stages, camera positions, game states) to generalise;
 * code that executes but is not in a linked unit (RAM trampolines, ROM stubs) is added as FIXED units: it occupies cache sets the optimiser must avoid;
 * the fragment is robust to code growth: `. = . + ((OFF - (. & 1023)) & 1023)` always lands the next unit at OFF mod 1024, a stale fragment only
   degrades; --eval --check-ld reports units that did not land where planned (wrong pattern, alignment, ...);
 * the report lists the worst conflicts (who evicts whom) and units larger than the cache (they conflict with themselves: split them)."""
import argparse, bisect, fnmatch, os, re, struct, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OBJDUMP = os.environ.get('V810_OBJDUMP', '/opt/v810-gcc/bin/v810-objdump')
READELF = os.environ.get('V810_READELF', '')      # llvm-readelf: used for section alignments when set (the V810 LLVM toolchain)
UBITS = 18

# ----------------------------------------------------------------------------------------------------------------------------------------- link map
def parse_map(path, sect=r'\.text'):
    lines = open(path, errors='replace').read().split('\n')
    if lines and re.match(r'^\s*VMA\s+LMA\s+Size\s+Align\s+Out\s+In\s+Symbol', lines[0]):
        return parse_lld_map(lines, sect)
    return parse_gnu_map(path, sect)

def parse_lld_map(lines, sect):
    """ld.lld -Map: columns VMA LMA Size Align, then the output section at indent 8+0, input sections at +8 ("file:(name)"), symbols at +16."""
    units, fill, inside, found = [], 0, False, False
    row = re.compile(r'^\s*([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(\d+) (\s*)(\S.*)$')
    for l in lines[1:]:
        m = row.match(l)
        if not m: continue
        addr, size, ind, rest = int(m.group(1), 16), int(m.group(3), 16), len(m.group(5)), m.group(6)
        if ind == 0:
            inside = bool(re.match(r'^(?:%s)$' % sect, rest)); found = found or inside; continue
        if not inside or ind != 8: continue
        mm = re.match(r'^(.*):\((\S+)\)$', rest)
        if not mm:
            if rest.startswith('<internal>') or rest.startswith('. ='): continue
            continue
        if size == 0: continue
        units.append(dict(name=mm.group(2), addr=addr, size=size, file=mm.group(1)))
    if not found: sys.exit('no output section matching %s in the map' % sect)
    units.sort(key=lambda u: u['addr'])
    for a, b in zip(units, units[1:]): fill += max(0, b['addr'] - a['addr'] - a['size'])
    return units, fill

def parse_gnu_map(path, sect=r'\.text'):
    """units = input sections of the output section(s) matching `sect` in a GNU ld map: dict(name, addr, size, file, pat); plus the padding (*fill*) bytes."""
    lines = open(path, errors='replace').read().split('\n')
    i = 0
    while i < len(lines) and not re.match(r'^(?:%s)\s+0x[0-9a-f]+\s+0x[0-9a-f]+' % sect, lines[i]): i += 1
    if i == len(lines): sys.exit('%s: no output section matching %s' % (path, sect))
    units, fill = [], 0
    i += 1
    pend = None
    while i < len(lines):
        l = lines[i]; i += 1
        if re.match(r'^\S', l) and not l.startswith('*'):               # next output section
            break
        m = re.match(r'^ \*fill\*\s+0x[0-9a-f]+\s+0x([0-9a-f]+)', l)
        if m: fill += int(m.group(1), 16); continue
        m = re.match(r'^ (\.\S*)\s*$', l)
        if m: pend = m.group(1); continue
        m = re.match(r'^ (\.\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', l)
        if m: name, addr, size, fn = m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4)
        else:
            m = re.match(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', l)
            if not (m and pend): pend = None; continue
            name, addr, size, fn = pend, int(m.group(1), 16), int(m.group(2), 16), m.group(3)
        pend = None
        if size == 0: continue
        units.append(dict(name=name, addr=addr, size=size, file=fn.strip()))
    return units, fill

def split_file(fn):
    """(archive path or None, object path/member name)"""
    m = re.match(r'^(.*?\.a)\(([^)]+)\)$', fn)
    return (m.group(1), m.group(2)) if m else (None, fn)

def label(u):
    arch, obj = split_file(u['file'])
    return '%s%s' % ((os.path.basename(arch) + ':') if arch else '', os.path.basename(obj))

def assign_keys(units):
    """key = (archive:object basename, section name, occurrence): stable between builds of the same sources."""
    seen = {}
    for u in sorted(units, key=lambda u: u['addr']):
        k = (label(u), u['name'])
        n = seen.get(k, 0); seen[k] = n + 1
        u['key'] = k + (n,)

def glob_match(pat, s):
    return fnmatch.fnmatchcase(s, pat.replace('[', '[[]'))

def ld_matches(pat, u):
    """does the linker script file pattern `pat` ([archive:]object) select unit u's file?"""
    arch, obj = split_file(u['file'])
    if ':' in pat:
        pa, po = pat.rsplit(':', 1)
        return arch is not None and glob_match(pa, arch) and glob_match(po, os.path.basename(obj))
    return arch is None and glob_match(pat, obj)

def assign_patterns(units):
    """shortest file pattern that selects only the unit's own object among the units with the same section name"""
    by_name = {}
    for u in units: by_name.setdefault(u['name'], []).append(u)
    for u in units:
        arch, obj = split_file(u['file'])
        path = arch if arch else obj
        parts = path.split('/')
        base = os.path.basename(obj)
        cands = [('*' if n == 1 else '*/') + '/'.join(parts[-n:]) for n in range(1, len(parts) + 1)] + [path]
        cands = [c if arch is None else '%s:%s' % (c, base) for c in cands]
        for c in cands:
            if all(not ld_matches(c, v) or v['file'] == u['file'] for v in by_name[u['name']]):
                u['pat'] = c; break
        else: u['pat'] = cands[-1]
        u['stmt'] = '%s(%s)' % (u['pat'], re.sub(r'([\[\]\*\?\\])', r'\\\1', u['name']))

def alignments(units):
    """section alignment (bytes) per unit from objdump -h of its object file / archive; 4 when unknown"""
    al = {}
    files = {}
    for u in units:
        arch, obj = split_file(u['file'])
        files.setdefault(arch or obj, []).append(u)
    for f, us in files.items():
        got = {}
        if READELF:
            try:
                out = subprocess.check_output([READELF, '-S', '-W', f], text=True, stderr=subprocess.DEVNULL)
                member = os.path.basename(f)
                for ln in out.splitlines():
                    m = re.match(r'^File: .*\(([^)]+)\)$', ln) or re.match(r'^File: (\S+)$', ln)
                    if m: member = os.path.basename(m.group(1)) if m.group(1) != f else f; continue
                    m = re.match(r'^\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+[0-9a-f]+\s+[0-9a-f]+\s+[0-9a-f]+\s+[0-9a-f]+\s+\S*\s+\d+\s+\d+\s+(\d+)\s*$', ln)
                    if m: got[(member, m.group(1))] = int(m.group(2)) or 1
            except (OSError, subprocess.CalledProcessError): pass
            for u in us:
                arch, obj = split_file(u['file'])
                al[id(u)] = got.get((os.path.basename(obj) if arch else obj, u['name']))
            continue
        try:
            out = subprocess.check_output([OBJDUMP, '-h', f], text=True, stderr=subprocess.DEVNULL)
            member = None
            for ln in out.splitlines():
                m = re.match(r'^(\S+):\s+file format', ln)
                if m: member = m.group(1); continue
                m = re.match(r'^\s*\d+\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+[0-9a-f]+\s+[0-9a-f]+\s+2\*\*(\d+)', ln)
                if m: got[(member, m.group(1))] = 1 << int(m.group(2))
        except (OSError, subprocess.CalledProcessError): pass
        for u in us:
            arch, obj = split_file(u['file'])
            al[id(u)] = got.get((os.path.basename(obj) if arch else obj, u['name']))
    for u in units:
        a = al.get(id(u))
        u['align'] = a if a else 4
        u['align_known'] = bool(a)
    return units

# ----------------------------------------------------------------------------------------------------------------------------------------- traces
def read_trace(path):
    t = np.fromfile(path, dtype=np.uint32)
    return (t & 0x3FFFFFFF).astype(np.int64), (t >> 30).astype(np.int8)

def exact_misses(addr, sets=128, block=8, sub=8):
    """exact direct-mapped sub-blocked cache simulation (vectorised): returns (misses, tag misses). Cold start."""
    a = addr
    cache = sets * block
    s = (a // block) % sets
    order = np.argsort(s, kind='stable')
    a, s = a[order], s[order]
    tag = a // cache
    sb = (a % block) // sub
    newrun = np.ones(len(a), dtype=bool)
    newrun[1:] = (s[1:] != s[:-1]) | (tag[1:] != tag[:-1])
    rid = np.cumsum(newrun) - 1
    nr = int(rid[-1]) + 1 if len(rid) else 0
    seen = np.zeros((nr, block // sub), dtype=bool)
    seen[rid, sb] = True
    return int(seen.sum()), nr

def dedupe_words(addr):
    w = addr >> 2
    keep = np.ones(len(addr), dtype=bool); keep[1:] = w[1:] != w[:-1]
    return keep

# ----------------------------------------------------------------------------------------------------------------------------------------- eval mode
def check_ld(ld, units):
    """every `OFF` directive + pattern line of the fragment against the actual addresses in the map: returns (placed, misplaced list)"""
    want = None; n = 0; bad = []
    for l in open(ld):
        m = re.match(r'\. = \. \+ \(\((\d+) - ', l)
        if m: want = int(m.group(1)); continue
        m = re.match(r'(\S+)\((\S+)\)(?:\s+/\* (\S+) (\d+) bytes)?', l)
        if m and want is not None:
            fpat, sect = m.group(1), re.sub(r'\\(.)', r'\1', m.group(2))
            found = [u for u in units if u['name'] == sect and ld_matches(fpat, u)]
            n += 1
            if not found: bad.append((sect, want, None)); want = None; continue
            if found[0]['addr'] % 1024 != want: bad.append((sect, want, found[0]['addr'] % 1024))
            want = None
    return n, bad

def eval_mode(args):
    cache = args.sets * args.block
    for spec in args.inputs:
        mp, tr, w = split_input(spec)
        units, fill = parse_map(mp, args.section)
        addr, kind = read_trace(tr)
        words = addr[dedupe_words(addr)]
        m, tm = exact_misses(words, args.sets, args.block, args.sub)
        emu = int((kind != 0).sum())
        print('%s: %d fetch refs, %d words, simulated misses %d (tag %d)%s' % (os.path.basename(tr), len(addr), len(words), m, tm,
              ', emulator reported %d (%+.2f%%)' % (emu, 100.0 * (m - emu) / max(emu, 1)) if emu or kind.any() else ''))
        print('  .text padding (*fill*) %d bytes, %d units' % (fill, len(units)))
        if args.check_ld:
            assign_patterns(units)
            n, bad = check_ld(args.check_ld, units)
            print('  %s: %d placed units, %d not at the planned offset' % (args.check_ld, n, len(bad)))
            for s_, want, got in bad[:20]: print('    %s: planned %d, actual %s' % (s_, want, got))

def build_optimiser():
    import hashlib
    src = os.path.join(HERE, 'layout_opt.c')
    h = hashlib.sha1(open(src, 'rb').read()).hexdigest()[:12]
    d = os.path.join(os.environ.get('XDG_CACHE_HOME', os.path.expanduser('~/.cache')), 'layout_opt')
    exe = os.path.join(d, 'layout_opt-' + h)
    if not os.path.exists(exe):
        os.makedirs(d, exist_ok=True)
        subprocess.check_call(['gcc', '-O3', '-march=native', '-fopenmp', '-o', exe, src])
    return exe

def split_input(spec):
    p = spec.split(':')
    if len(p) >= 3 and re.match(r'^[0-9.]+$', p[-1]): return ':'.join(p[:-2]), p[-2], float(p[-1])
    return p[0], p[1], 1.0

# ----------------------------------------------------------------------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pos', nargs='*', help='old form: MAP TRACE OUT.ld')
    ap.add_argument('--in', dest='inputs', action='append', default=[], metavar='MAP:TRACE[:WEIGHT]')
    ap.add_argument('-o', '--out')
    ap.add_argument('--passes', type=int, default=4)
    ap.add_argument('--seconds', type=int, default=120, help='search budget (multi-start + local search)')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--opt', default=None, help='optimiser binary (default: layout_opt.c compiled on demand into ~/.cache/layout_opt)')
    ap.add_argument('--section', default=r'\.text', help='regex of the output section(s) holding the code')
    ap.add_argument('--sets', type=int, default=128); ap.add_argument('--block', type=int, default=8); ap.add_argument('--sub', type=int, default=8)
    ap.add_argument('--compress', type=int, default=256, help='longest loop period folded (events); 0 = off')
    ap.add_argument('--no-fill', action='store_true', help='do not put cold units into the gaps between hot ones')
    ap.add_argument('--validate', action='store_true', help='also train on the first half of every trace and report the second half')
    ap.add_argument('--keep-current', action='store_true', help='only descend from the current layout (fast, never worse than the build you traced)')
    ap.add_argument('--eval', action='store_true')
    ap.add_argument('--check-ld')
    ap.add_argument('--top', type=int, default=16)
    a = ap.parse_args()
    if len(a.pos) == 3 and not a.inputs and not a.eval: a.inputs = ['%s:%s' % (a.pos[0], a.pos[1])]; a.out = a.pos[2]
    if not a.inputs: ap.error('need --in MAP:TRACE')
    if a.eval: return eval_mode(a)
    if not a.out: ap.error('need -o OUT.ld')
    cache = a.sets * a.block
    a.opt = a.opt or build_optimiser()

    # ---- target map and the units of every input
    ins = []
    for spec in a.inputs:
        mp, tr, w = split_input(spec)
        units, fill = parse_map(mp, a.section)
        units.sort(key=lambda u: u['addr'])
        assign_keys(units)
        ins.append(dict(map=mp, trace=tr, weight=w, units=units, fill=fill))
    ref = ins[0]['units']
    assign_patterns(ref); alignments(ref)
    refkey = {u['key']: i for i, u in enumerate(ref)}
    print('target %s: %d units, %d bytes of code, %d bytes of padding' % (ins[0]['map'], len(ref), sum(u['size'] for u in ref), ins[0]['fill']))

    # ---- events: (reference unit id | fixed, offset), per input, consecutive same-word fetches collapsed
    FIXED = -2
    streams = []                                   # per input: (gid int64 array, off2/abs int64 array)
    for inp in ins:
        us = inp['units']
        starts = np.array([u['addr'] for u in us], dtype=np.int64); sizes = np.array([u['size'] for u in us], dtype=np.int64)
        kid = np.array([refkey.get(u['key'], -1) for u in us], dtype=np.int64)
        addr, kind = read_trace(inp['trace'])
        keep = dedupe_words(addr); addr = addr[keep]
        idx = np.searchsorted(starts, addr, side='right') - 1
        ci = np.clip(idx, 0, None)
        inside = (idx >= 0) & (addr < starts[ci] + sizes[ci])
        gid = np.where(inside, kid[ci], FIXED)
        off = np.where(inside, addr - starts[ci], addr)
        dropped = int((inside & (kid[ci] < 0)).sum())
        print('  %s (weight %g): %d fetch refs -> %d words%s' % (os.path.basename(inp['trace']), inp['weight'], keep.size, len(addr),
              ', %d in units absent from the target (dropped)' % dropped if dropped else ''))
        k = gid != -1
        streams.append((gid[k], off[k], addr[k]))
    # fixed pseudo-units: code outside every linked unit (RAM trampolines, ROM stubs) still lives in the cache
    fw = np.unique(np.concatenate([s[2][s[0] == FIXED] >> 2 for s in streams]))
    fixed = []
    if len(fw):
        brk = np.nonzero(np.diff(fw) != 1)[0] + 1
        fixed = [(int(r[0]) << 2, (int(r[-1]) - int(r[0]) + 1) << 2) for r in np.split(fw, brk)]
        print('fixed (non-unit) code: ' + ', '.join('%x+%d' % r for r in fixed[:12]) + (' ...' if len(fixed) > 12 else ''))
    fs = np.array([f[0] for f in fixed], dtype=np.int64)
    nref = len(ref)
    allid, alloff, seg_in = [], [], []
    for n, (gid, off, addr) in enumerate(streams):
        gid = gid.copy(); off = off.copy()
        m = gid == FIXED
        if m.any():
            fi = np.searchsorted(fs, addr[m], side='right') - 1
            gid[m] = nref + fi; off[m] = addr[m] - fs[fi]
        allid.append(gid); alloff.append(off >> 1); seg_in.append(len(gid))
    cnt = np.bincount(np.concatenate(allid), minlength=nref + len(fixed))
    active = [i for i in range(nref + len(fixed)) if cnt[i] > 0]
    if len(active) >= 1 << (32 - UBITS): sys.exit('too many active units (%d)' % len(active))
    cid = np.full(nref + len(fixed), -1, dtype=np.int64)
    for c, g in enumerate(active): cid[g] = c
    first = ref[0]                                  # the entry code (lowest address) stays where it is
    def unit_rec(g):
        if g < nref:
            u = ref[g]; step = max(4, u['align']); return u['size'], u['addr'] % step, u['addr'] % cache, step, u is first
        f = fixed[g - nref]; return f[1], 0, f[0] % cache, 4, True
    with tempfile.TemporaryDirectory(prefix='layout') as tmp:
        evs, segs = [], []
        pos = 0
        W = 100
        for n, (gid, off2) in enumerate(zip(allid, alloff)):
            if off2.max() >= 1 << UBITS: sys.exit('a unit is larger than %d KB: split it' % (1 << (UBITS + 1) >> 10))
            e = ((cid[gid].astype(np.uint64) << UBITS) | off2.astype(np.uint64)).astype(np.uint32)
            evs.append(e)
            w = int(round(ins[n]['weight'] * W))
            L = len(e)
            if a.validate: segs.append((pos, pos + L // 2, w, 1)); segs.append((pos + L // 2, pos + L, w, 0))
            else: segs.append((pos, pos + L, w, 1))
            pos += L
        evf, unf, sgf, of = (os.path.join(tmp, x) for x in ('ev.bin', 'units.bin', 'segs.txt', 'ofs.txt'))
        np.concatenate(evs).tofile(evf)
        with open(unf, 'wb') as f:
            for g in active:
                size, res, org, step, fx = unit_rec(g)
                f.write(struct.pack('<IIII', size | (0x80000000 if fx else 0), res, org, step))
        def run_opt(segs, secs, extra=()):
            with open(sgf, 'w') as f:
                for s in segs: f.write('%d %d %d %d\n' % s)
            cmd = [a.opt, evf, unf, sgf, of, '--passes', str(a.passes), '--seconds', str(secs), '--seed', str(a.seed), '--compress', str(a.compress),
                   '--sets', str(a.sets), '--block', str(a.block), '--sub', str(a.sub)] + list(extra)
            subprocess.check_call(cmd)
            stats = [tuple(int(x) for x in l.split()) for l in open(of + '.stats')]
            return stats
        if a.validate:
            print('--- validation: train on the first half of every trace')
            st = run_opt(segs, max(10, a.seconds // 3), ['--keep-current'] if a.keep_current else [])
            tb = sum(s[3] * s[1] for s in st if s[2]); ta = sum(s[4] * s[1] for s in st if s[2])
            hb = sum(s[3] * s[1] for s in st if not s[2]); ha = sum(s[4] * s[1] for s in st if not s[2])
            print('VALIDATION  trained halves: %d -> %d (%.1f%%)   held-out halves: %d -> %d (%.1f%%)' % (tb, ta, -100.0 * (ta - tb) / max(tb, 1), hb, ha, -100.0 * (ha - hb) / max(hb, 1)))
            segs = [(segs[i][0], segs[i + 1][1], segs[i][2], 1) for i in range(0, len(segs), 2)]
        print('--- optimising on the whole traces')
        st = run_opt(segs, a.seconds, ['--keep-current'] if a.keep_current else [])
        ofs = {}
        for l in open(of):
            i, o = l.split(); ofs[active[int(i)]] = int(o)
        miss = {}
        for l in open(of + '.misses'):
            i, m, c = l.split(); miss[active[int(i)]] = (int(m), int(c))
        pairs = sorted(((int(c), active[int(v)], active[int(e)]) for v, e, c in (l.split() for l in open(of + '.pairs'))), reverse=True)
    name = lambda g: (ref[g]['name'] + ' ' + label(ref[g])) if g < nref else 'fixed code %x+%d' % fixed[g - nref]
    b = sum(s[3] * s[1] for s in st); o_ = sum(s[4] * s[1] for s in st)
    print('RESULT  weighted simulated misses %d -> %d (%.1f%%)' % (b, o_, -100.0 * (o_ - b) / max(b, 1)))
    for n, s in enumerate(st):
        print('  trace %d %-24s misses %9d -> %9d (%.1f%%)' % (n, os.path.basename(ins[n]['trace']), s[3], s[4], -100.0 * (s[4] - s[3]) / max(s[3], 1)))
    # ---- diagnostics
    print('top miss sources (misses, fetch events, bytes, unit):')
    for g, (m, c) in sorted(miss.items(), key=lambda kv: -kv[1][0])[:a.top]:
        print('  %9d %10d %6d  %s%s' % (m, c, unit_rec(g)[0], name(g), '   <-- bigger than the cache: conflicts with itself, split it' if unit_rec(g)[0] > cache else ''))
    print('worst conflicts (victim <- evicted by, misses):')
    for c, v, e in pairs[:a.top]: print('  %9d  %s  <-  %s%s' % (c, name(v), name(e), '  (itself)' if v == e else ''))
    # ---- fragment
    hot = [g for g in active if g < nref and ref[g] is not first]
    hot.sort(key=lambda g: (ofs[g], -cnt[g]))
    laps, rest = [], hot[:]
    while rest:
        cur = 0; lap = []; nxt = []
        for g in rest:
            if ofs[g] >= cur: lap.append(g); cur = ofs[g] + ref[g]['size']
            else: nxt.append(g)
        laps.append(lap); rest = nxt
    seq = [g for lap in laps for g in lap]
    inseq = set(seq)
    cold = [u for u in ref if u is not first and refkey[u['key']] not in inseq]
    cold.sort(key=lambda u: -u['size'])
    cold_total = sum(u['size'] for u in cold)
    out = ['/* generated by tools/icache/layout.py: hot code units at chosen offsets mod %d, cold units fill the gaps. Do not edit. */' % cache,
           '%s   /* first: entry code */' % first['stmt']]
    cur = (first['addr'] + first['size']) % cache
    padding = filled = 0
    used = set()
    for g in seq:
        u = ref[g]
        target = cur + (ofs[g] - cur) % cache          # absolute (mod-free) position where the hot unit must start
        c = cur
        if not a.no_fill:
            while True:
                best = None
                for cu in cold:
                    if id(cu) in used: continue
                    end = (c + cu['align'] - 1) // cu['align'] * cu['align'] + cu['size'] + (0 if cu['align_known'] else 12)
                    if end <= target: best = cu; break
                if best is None: break
                used.add(id(best))
                c = (c + best['align'] - 1) // best['align'] * best['align'] + best['size']
                out.append('%s   /* fill %d bytes */' % (best['stmt'], best['size']))
                filled += best['size']
        padding += target - c
        out.append('. = . + ((%d - (. & %d)) & %d);' % (ofs[g], cache - 1, cache - 1))
        out.append('%s   /* %s %d bytes, %d fetches */' % (u['stmt'], u['name'], u['size'], cnt[g]))
        cur = (ofs[g] + u['size']) % cache
    open(a.out, 'w').write('\n'.join(out) + '\n')
    print('wrote %s: %d hot units (%d bytes) in %d laps, %d cold units (%d bytes) filled into gaps, %d bytes of padding left (cold code total %d bytes)' % (
        a.out, len(seq), sum(ref[g]['size'] for g in seq), len(laps), len(used), filled, padding, cold_total))

if __name__ == '__main__':
    main()
