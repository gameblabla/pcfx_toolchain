#!/usr/bin/env python3
"""v810sim.py: reports from a pcfxemu cycle trace (V810_KTRACE_OUT) replayed by v810sim.c.

  v810sim.py TRACE.kt --elf PROGRAM.elf [options] [-- v810sim.c what-if options]

  --top N             functions listed (default 25)
  --king N            KING-writing functions listed, with their write instructions (default 8)
  --annotate F[,F]    disassembly of these functions with per-instruction cycles and stalls (name with or without the leading _)
  --try-uncached N    replay once per KING-writing function (the top N by KING-bus writes) with that function fetched cache-off
  --pages N           the N largest DRAM page conflicts: who changed the page (code fetch / load / store, function, data
                      symbol of the page) against who had opened it
  --csv FILE          keep the per-address table
  --sim PATH          the v810sim binary (default: built from v810sim.c next to this script into ~/.cache/v810sim)

Everything after `--` goes to v810sim.c (--latch N, --latch-idle N, --uncached LO-HI, --no-flag LO-HI|all, --no-agen LO-HI|all, --no-kwait, ...):
with one, the function table gets the what-if column. Emulator model only: a replay of pcfxemu, not retail hardware timing.
"""
import argparse, bisect, csv, hashlib, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def llvm_tool(name):
    for d in (os.environ.get('V810_LLVM'), os.environ.get('PCFX_TOOLCHAIN_DIR') and os.path.join(os.environ['PCFX_TOOLCHAIN_DIR'], 'v810-llvm'),
              os.path.join(HERE, '..', '..', 'toolchain', 'v810-llvm'), '/opt/v810-llvm'):
        if d and os.path.exists(os.path.join(d, 'bin', name)):
            return os.path.join(d, 'bin', name)
    t = shutil.which(name)
    if t:
        return t
    sys.exit('v810sim.py: no %s (set V810_LLVM)' % name)


def build_sim():
    src = os.path.join(HERE, 'v810sim.c')
    h = hashlib.sha1(open(src, 'rb').read()).hexdigest()[:12]
    d = os.path.join(os.path.expanduser('~'), '.cache', 'v810sim')
    exe = os.path.join(d, 'v810sim-' + h)
    if not os.path.exists(exe):
        os.makedirs(d, exist_ok=True)
        cc = os.environ.get('HOSTCC', 'cc')
        subprocess.check_call([cc, '-O2', '-Wall', '-o', exe + '.tmp', src])
        os.rename(exe + '.tmp', exe)
    return exe


def symbols(elf):
    """function symbols: sorted list of (start, end, name)"""
    out = subprocess.check_output([llvm_tool('llvm-nm'), '-n', '-S', '--defined-only', elf], text=True)
    syms = []
    for l in out.splitlines():
        p = l.split()
        if len(p) == 4 and p[2] in 'tTwW':
            syms.append((int(p[0], 16), int(p[0], 16) + int(p[1], 16), p[3]))
        elif len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), None, p[2]))
    syms.sort()
    fixed = []
    for i, (a, e, n) in enumerate(syms):
        if e is None or e <= a:
            e = syms[i + 1][0] if i + 1 < len(syms) else a + 4
        fixed.append((a, e, n))
    return fixed


class Sym:
    def __init__(self, syms):
        self.syms = syms
        self.starts = [s[0] for s in syms]

    def name(self, pc):
        i = bisect.bisect_right(self.starts, pc) - 1
        if i >= 0 and pc < self.syms[i][1]:
            return self.syms[i][2]
        return '?%06x' % pc if pc >= 0 else '(outside RAM)'

    def find(self, name):
        for want in (name, '_' + name):
            for a, e, n in self.syms:
                if n == want:
                    return a, e, n
        return None


def run_sim(sim, trace, args, csvf):
    r = subprocess.run([sim, trace, '--csv', csvf] + args, text=True, capture_output=True)
    if r.returncode not in (0, 3):
        sys.exit('v810sim failed:\n' + r.stdout + r.stderr)
    return r.stdout


def read_csv(path):
    rows = []
    with open(path) as f:
        for d in csv.DictReader(f):
            pc = -1 if d['pc'].startswith('-') else int(d['pc'], 16)
            rows.append((pc, {k: int(v) for k, v in d.items() if k != 'pc'}))
    return rows


def by_function(rows, sym):
    fn = {}
    for pc, d in rows:
        n = sym.name(pc)
        a = fn.setdefault(n, {})
        for k, v in d.items():
            a[k] = a.get(k, 0) + v
    return fn


def data_symbols(elf):
    out = subprocess.check_output([llvm_tool('llvm-nm'), '-n', '-S', '--defined-only', elf], text=True)
    syms = []
    for l in out.splitlines():
        p = l.split()
        if len(p) == 4 and p[2] in 'dDbBrRsSgG':
            syms.append((int(p[0], 16), int(p[0], 16) + max(int(p[1], 16), 1), p[3]))
    syms.sort()
    return syms


def page_name(page, kind, sym, dsyms):
    """what lives in the 2 KB page: the function (code) or the data symbols overlapping it"""
    if kind == 0:
        return 'code ' + sym.name(page)
    names = [n for a, e, n in dsyms if a < page + 2048 and e > page]
    if not names:
        return 'page %06x' % page
    big = max(((min(e, page + 2048) - max(a, page), n) for a, e, n in dsyms if a < page + 2048 and e > page))[1]
    return big + ('' if len(names) == 1 else ' (+%d)' % (len(names) - 1))


def disasm(elf, lo, hi):
    out = subprocess.check_output([llvm_tool('llvm-objdump'), '-d', '--no-show-raw-insn', '--start-address=0x%x' % lo,
                                   '--stop-address=0x%x' % hi, elf], text=True)
    ins = {}
    for l in out.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\s+(.*)', l)
        if m:
            ins[int(m.group(1), 16)] = m.group(2).strip().replace('\t', ' ')
    return ins


def main():
    argv = sys.argv[1:]
    extra = []
    if '--' in argv:
        i = argv.index('--')
        argv, extra = argv[:i], argv[i + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('trace')
    ap.add_argument('--elf', required=True)
    ap.add_argument('--top', type=int, default=25)
    ap.add_argument('--king', type=int, default=8)
    ap.add_argument('--annotate', default='')
    ap.add_argument('--try-uncached', type=int, default=0)
    ap.add_argument('--csv')
    ap.add_argument('--pages', type=int, default=0)
    ap.add_argument('--sim')
    a = ap.parse_args(argv)

    sim = a.sim or build_sim()
    sym = Sym(symbols(a.elf))
    tmp = tempfile.mkdtemp(prefix='v810sim.')
    csvf = a.csv or os.path.join(tmp, 'pc.csv')
    pagef = os.path.join(tmp, 'pages.csv')
    out = run_sim(sim, a.trace, extra + (['--pages', pagef] if a.pages else []), csvf)
    sys.stdout.write(out)
    m = re.search(r'fields (\d+)\.\.(\d+)', out)
    fields = int(m.group(2)) - int(m.group(1)) + 1 if m else 1
    rows = read_csv(csvf)
    what = bool(extra) and 'new_cycles' in rows[0][1] if rows else False
    fn = by_function(rows, sym)
    total = sum(d['cycles'] for d in fn.values()) or 1

    print('\nFunctions by cycles (a field = /%d; stall columns are cycles in the function; dram = page changes of loads (a fetch\'s are'
          ' in fetch); ld-solo = loads not right after a load or mul/div, 1 clk each that clustering could save;'
          ' br-busy = 1 clk more at a taken branch after a load, store, port access or MUL):' % fields)
    hdr = '%-30s %9s %6s %7s %6s %7s %6s %8s %7s %6s %6s %7s %7s' % ('function', 'cycles', '%', 'fetch', 'flag', 'ld-addr', 'dram', 'kram-st', 'kbus-w', 'ld-w', 'dramq', 'ld-solo', 'br-busy')
    if what:
        hdr += ' %10s %8s' % ('what-if', 'change')
    print(hdr)
    for n, d in sorted(fn.items(), key=lambda kv: -kv[1]['cycles'])[:a.top]:
        l = '%-30s %9d %6.2f %7d %6d %7d %6d %8d %7d %6d %6d %7d %7d' % (n[:30], d['cycles'], 100.0 * d['cycles'] / total, d['fetch'], d['flag'],
                                                         d['agen'], d['dram_pen'], d['kram_stall'], d['kbus_wait'], d['ld_wait'], d['dram_queue'], d['ld_solo'], d['br_busy'])
        if what:
            l += ' %10d %+8d' % (d['new_cycles'], d['new_cycles'] - d['cycles'])
        print(l)
    if what:
        print('\nLargest what-if changes by function:')
        for n, d in sorted(fn.items(), key=lambda kv: -abs(kv[1]['new_cycles'] - kv[1]['cycles']))[:a.top]:
            if d['new_cycles'] != d['cycles']:
                print('  %-30s %+9d  (%d -> %d)' % (n[:30], d['new_cycles'] - d['cycles'], d['cycles'], d['new_cycles']))

    kfn = [(n, d) for n, d in fn.items() if d['kram_writes'] or d['kbus_writes']]
    if kfn:
        kst = sum(d['kram_stall'] for _, d in kfn)
        kwr = sum(d['kram_writes'] for _, d in kfn)
        print('\nKING writes: %d KRAM data writes (%.0f a field), CPU stalled %d cycles at them (%.0f a field, %.1f%% of all cycles, %.2f a write)'
              % (kwr, kwr / fields, kst, kst / fields, 100.0 * kst / total, kst / kwr if kwr else 0))
        print('  stall = cycles the CPU waited at the write (the two-deep write queue full behind the KRAM latch): independent work up to')
        print('  that many cycles placed before the write would cost nothing. gap = cycles since the CPU reached the previous KRAM write (inside')
        print('  a burst: a gap of 256 or more starts one); latch = clk the latch held each word; idle = clk the latch sat empty before the write.')
        print('%-30s %8s %7s %9s %7s %7s %7s %7s %8s %8s' % ('function', 'KRAM-wr', 'bursts', 'stall', 'st/wr', 'gap/wr', 'latch', 'idle/wr', 'reg-wr', 'reg-wait'))
        for n, d in sorted(kfn, key=lambda kv: -(kv[1]['kram_stall'] + kv[1]['kbus_wait']))[:max(a.king, 1) * 2]:
            w = d['kram_writes'] or 1
            wi = (d['kram_writes'] - d['kram_bursts']) or 1
            print('%-30s %8d %7d %9d %7.2f %7.2f %7.2f %7.2f %8d %8d' % (n[:30], d['kram_writes'], d['kram_bursts'], d['kram_stall'], d['kram_stall'] / w,
                                                                d['kram_gap'] / wi, d['kram_drain'] / w, d['kram_slack'] / wi,
                                                                d['kbus_writes'], d['kbus_wait']))
        shown = sorted(kfn, key=lambda kv: -(kv[1]['kram_stall'] + kv[1]['kbus_wait']))[:a.king]
        for n, d in shown:
            s = sym.find(n)
            if not s:
                continue
            ins = disasm(a.elf, s[0], s[1])
            print('\n  %s: the KING-bus writes' % n)
            print('  %-8s %-34s %8s %8s %7s %7s %7s' % ('pc', 'instruction', 'count', 'stall', 'st/wr', 'gap/wr', 'idle/wr'))
            for pc, r in rows:
                if s[0] <= pc < s[1] and (r['kram_writes'] or r['kbus_writes']):
                    w = r['kram_writes'] or r['kbus_writes']
                    wi = (r['kram_writes'] - r['kram_bursts']) or 1
                    st = r['kram_stall'] + r['kbus_wait']
                    print('  %08x %-34s %8d %8d %7.2f %7.2f %7.2f' % (pc, ins.get(pc, '?')[:34], r['count'], st, st / w,
                                                                 r['kram_gap'] / wi if r['kram_writes'] else 0,
                                                                 r['kram_slack'] / wi if r['kram_writes'] else 0))

    if a.pages:
        dsyms = data_symbols(a.elf)
        kn = ('fetch', 'load', 'store')
        agg = {}
        with open(pagef) as f:
            for d in csv.DictReader(f):
                pc = -1 if d['pc'].startswith('-') else int(d['pc'], 16)
                ppc = -1 if d['prev_pc'].startswith('-') else int(d['prev_pc'], 16)
                k, pk = int(d['kind']), int(d['prev_kind'])
                key = (sym.name(pc), k, page_name(int(d['page'], 16), k, sym, dsyms), sym.name(ppc), pk,
                       page_name(int(d['prev_page'], 16), pk, sym, dsyms))
                agg[key] = agg.get(key, 0) + int(d['count'])
        cpu = sum(c for key, c in agg.items() if key[1] != 2)
        print('\nDRAM page conflicts (2 KB pages, one open at a time; 3 clk each, on the CPU for a fetch or load, on the posted write for a'
              ' store): %d page changes charged to the CPU = %d cycles' % (cpu, 3 * cpu))
        print('%9s %8s  %-26s %-5s %-30s <- %-26s %-5s %s' % ('changes', 'cycles', 'by function', 'kind', 'page', 'opened by', 'kind', 'page'))
        for key, c in sorted(agg.items(), key=lambda kv: -kv[1])[:a.pages]:
            print('%9d %8d  %-26s %-5s %-30s <- %-26s %-5s %s' % (c, 3 * c if key[1] != 2 else 0, key[0][:26], kn[key[1]], key[2][:30],
                                                                key[3][:26], kn[key[4]], key[5]))

    for name in [x for x in a.annotate.split(',') if x]:
        s = sym.find(name)
        if not s:
            print('\nno function %s' % name)
            continue
        ins = disasm(a.elf, s[0], s[1])
        stat = {pc: r for pc, r in rows if s[0] <= pc < s[1]}
        print('\n%s (0x%x..0x%x): per executed instruction: clk, fetch (the trace\'s: cache misses, hit waits, cache-off words), flag stall,'
              ' load-address wait, KRAM stall, KING-bus wait, load wait, DRAM page' % (s[2], s[0], s[1]))
        print('%-8s %-40s %8s %6s %5s %5s %6s %6s %6s %5s %5s' % ('pc', 'instruction', 'count', 'clk', 'fetch', 'flag', 'ldadr', 'kram', 'kbus', 'ldw', 'page'))
        for pc in sorted(ins):
            r = stat.get(pc)
            if not r:
                print('%08x %-40s' % (pc, ins[pc][:40]))
                continue
            c = r['count']
            print('%08x %-40s %8d %6.2f %5.2f %5.2f %6.2f %6.2f %6.2f %5.2f %5.2f' % (pc, ins[pc][:40], c, r['cycles'] / c, r['fetch'] / c,
                                                                                 r['flag'] / c, r['agen'] / c, r['kram_stall'] / c,
                                                                                 r['kbus_wait'] / c, r['ld_wait'] / c, r['dram_pen'] / c))

    if a.try_uncached:
        cand = sorted(kfn, key=lambda kv: -(kv[1]['kram_writes'] + kv[1]['kbus_writes']))[:a.try_uncached]
        print('\nCache-off what-if per KING-writing function (that function fetched with the cache off, --unc-toggle clk per entry and exit, default 17: ldsr chcw):')
        print('%-30s %10s %10s %8s' % ('function', 'cycles', 'change', '%'))
        base = 0
        if extra:      # measure against the same what-if without the cache-off range
            o = run_sim(sim, a.trace, extra + ['--quiet'], os.path.join(tmp, 'u.csv'))
            m = re.search(r'what-if change: ([+-]\d+) cycles', o)
            base = int(m.group(1)) if m else 0
            print('(against the what-if given after --, %+d cycles)' % base)
        for n, d in cand:
            s = sym.find(n)
            if not s:
                continue
            o = run_sim(sim, a.trace, extra + ['--quiet', '--uncached', '%x-%x' % (s[0], s[1])], os.path.join(tmp, 'u.csv'))
            m = re.search(r'what-if change: ([+-]\d+) cycles', o)
            if m:
                ch = int(m.group(1)) - base
                print('%-30s %10d %+10d %+8.2f' % (n[:30], d['cycles'], ch, 100.0 * ch / total))
        print('(cache-off fetch: pcfxemu\'s 4-word prefetch queue (V810_RDOP), matched to the emulator\'s own cache-off code; a function'
              ' only, its callees stay cached; CHCW toggles charged --unc-toggle clk (default 17: ldsr chcw in pcfxemu); the once-a-line bus hold is applied to each fetch word)')
    if not a.csv:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    main()
