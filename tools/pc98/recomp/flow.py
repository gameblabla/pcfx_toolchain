"""What tools/recomp/gen.py has to know of the whole program before it writes C.

Every function but the main program leaves the stack as it found it (checked here), so pushes and pops are locals.  Then, over all calls:

values    what is known of a register at each place: bits (a mask and what they are), and whether it still is what the function got in some register.
          So segments are numbers, an address is even or odd, and a function that saves a register is known to keep it.
liveness  which halves of registers, slots of the stack and flags are still wanted.  So a function gets the registers it reads and gives back those it
          changed that some caller reads; what nobody wants is not translated.

A register's halves are 'al', 'ah' ..; the others are whole.  A slot of the stack is ('l', depth) and ('h', depth); flags are 'c', 'z', 's', 'o'."""
from capstone import x86

REGS = ('ax', 'bx', 'cx', 'dx', 'si', 'di', 'bp', 'ds', 'es')
LOW = {'al': 'ax', 'bl': 'bx', 'cl': 'cx', 'dl': 'dx'}
HIGH = {'ah': 'ax', 'bh': 'bx', 'ch': 'cx', 'dh': 'dx'}
HALVES = {r: (r[0] + 'l', r[0] + 'h') for r in ('ax', 'bx', 'cx', 'dx')}
HALVES.update({r: (r,) for r in ('si', 'di', 'bp', 'ds', 'es')})
WHOLE = {**LOW, **HIGH, **{r: r for r in REGS}}
FLAGS = ('c', 'z', 's', 'o')
TOP = (0, 0, None)
REG, MEM, IMM = x86.X86_OP_REG, x86.X86_OP_MEM, x86.X86_OP_IMM


def const(v):
    return (0xFFFF, v & 0xFFFF, None)


def join(a, b):
    if a == b:
        return a
    m = a[0] & b[0] & ~(a[1] ^ b[1]) & 0xFFFF
    return (m, a[1] & m, a[2] if a[2] == b[2] else None)


def add(a, b, carry=0):
    """Known bits of a + b + carry, as LLVM has it."""
    a0, b0 = ~a[1] & a[0], ~b[1] & b[0]                      # known to be 0
    high = (~a0 & 0xFFFF) + (~b0 & 0xFFFF) + carry
    low = a[1] + b[1] + carry
    known = ~(high ^ a0 ^ b0) | (low ^ a[1] ^ b[1])
    m = a[0] & b[0] & known & 0xFFFF
    return (m, low & m, None)


def inv(a):
    return (a[0], ~a[1] & a[0], None)


def most(v):
    return (v[1] | ~v[0]) & 0xFFFF


class State:
    __slots__ = ('r', 's')

    def __init__(self, r, s):
        self.r, self.s = r, s

    def copy(self):
        return State(dict(self.r), list(self.s))

    def join(self, o):
        """True if this one got wider."""
        changed = False
        for k in REGS:
            v = join(self.r[k], o.r[k])
            if v != self.r[k]:
                self.r[k], changed = v, True
        if len(o.s) < len(self.s):
            del self.s[len(o.s):]
            changed = True
        for k in range(len(self.s)):
            v = join(self.s[k], o.s[k])
            if v != self.s[k]:
                self.s[k], changed = v, True
        return changed


def entry_state():
    return State({r: (0, 0, r) for r in REGS}, [])


class Flow:
    """g: gen.py's Gen: funcs, succ, flags_set, READS .. and what calls are (site)."""

    def __init__(self, g):
        self.g = g
        self.known_reads, self.known_writes = {}, {}
        self.entry = {}                              # function: State, its registers when it is called
        self.exit = {}                               # function: registers when it returns
        self.before = {}                             # function: {address: State}
        self.cells = {}                              # (module, address): the only value a word of the module's own data ever gets
        self.values()
        self.wanted = {f: set() for f in self.g.funcs}      # of what it changed or the flags it leaves, what callers read
        self.live = {f: {} for f in self.g.funcs}           # before each instruction
        self.liveness()

    # ---- values ----
    def values(self):
        g = self.g
        users = {}
        self.callers = users
        work = []
        self.cell_readers = {}

        def reach(f, st, by=None):
            if by is not None:
                users.setdefault(f, set()).add(by)
            new = State({r: (v[0], v[1], r) for r, v in st.r.items()}, [])
            if f not in self.entry:
                self.entry[f] = new
            elif not self.entry[f].join(new):
                return
            if f not in work:
                work.append(f)
        self.reach = reach
        for f, facts in g.roots.items():
            reach(f, State({r: facts.get(r, TOP) for r in REGS}, []))
        while work:
            self.walk(work.pop(0), reach, work)
            if not work:                             # cells that are read and that nothing puts anything in
                for cell in set(self.cell_readers) - set(self.cells):
                    self.cells[cell] = TOP
                    work.extend(u for u in self.cell_readers[cell] if u not in work)

    def walk(self, f, reach, work):
        g = self.g
        code, main = g.funcs[f], f == g.main
        before, todo = {}, [(f[1], self.entry[f].copy())]
        if main:
            todo += [(r, State({k: facts.get(k, TOP) for k in REGS}, [])) for r, facts in g.restarts.items()]
        old_exit, out = self.exit.get(f), None
        while todo:
            a, st = todo.pop()
            if a in before:
                if not main:
                    assert len(before[a].s) == len(st.s), ('stack', f, hex(a))
                if not before[a].join(st):
                    continue
            else:
                before[a] = st
            i = code[a]
            st = before[a].copy()
            fast = g.fast.get((f[0], a))
            if fast:
                fast.value(st) if fast.value else None
            cells = [c for c in (g.cell(f, i, o) for o in (i.operands[1:] if i.mnemonic == 'mov' else i.operands) if o.type == MEM) if c]
            for c in cells:
                self.cell_readers.setdefault(c, set()).add(f)
            if any(c not in self.cells for c in cells):         # its value is not known yet: nor is what comes after
                continue
            nx, leaves = g.succ(f, a, i)
            if g.is_call(i):
                st = self.after_call(f, a, i, st, reach)
                if st is None:                       # it is not known yet that it comes back
                    continue
            elif leaves and i.mnemonic == 'jmp':
                g.site(f, a, i, st, self)            # to a hook or the main program: nothing comes back here
                hook = g.jump_hook(i)
                if hook is not None:
                    self.hook_done(hook, st)
                    out = st if out is None else out if not out.join(st) else out
                continue
            else:
                self.step(f, a, i, st, work, reach)
            if leaves:
                if not main:
                    assert not st.s, ('stack at the end', f, hex(a))
                if out is None:
                    out = st
                else:
                    out.join(st)
                continue
            todo += [(n, st.copy() if k else st) for k, n in enumerate(nx)]
        self.before[f] = before
        if out is not None:
            new = dict(out.r)
            if old_exit is None or any(join(old_exit[r], new[r]) != old_exit[r] for r in REGS):
                self.exit[f] = new if old_exit is None else {r: join(old_exit[r], new[r]) for r in REGS}
                work.extend(u for u in self.callers.get(f, ()) if u not in work)

    def hook_done(self, hook, st):
        for r in self.g.hook_effect(hook, st)[1]:
            if r in WHOLE:
                st.r[WHOLE[r]] = TOP

    def after_call(self, f, a, i, st, reach):
        s = self.g.site(f, a, i, st, self)
        if s.ax is not None:
            st.r['ax'], st.r['bp'] = const(s.ax), const(s.bp)
        if s.hook is not None:
            bp = s.kept_bp
            self.hook_done(s.hook, st)
            if bp is not None:
                st.r['bp'] = bp
            return st
        done = None
        for t in s.targets:
            if t not in self.g.funcs:                # a hook in a table
                r = State(dict(st.r), [])
                self.hook_done(t[1], r)
                r = r.r
            else:
                reach(t, st, f)
                e = self.exit.get(t)
                if e is None:
                    continue
                r = {k: (st.r[e[k][2]] if e[k][2] else e[k]) for k in REGS}
                r = {k: self.meet(r[k], e[k]) for k in REGS}
            done = r if done is None else {k: join(done[k], r[k]) for k in REGS}
        if done is None:
            return None
        if s.kept_bp is not None:
            done['bp'] = s.kept_bp
        return State(done, st.s)

    @staticmethod
    def meet(a, b):
        return (a[0] | b[0], a[1] | b[1], a[2])

    # one instruction
    def get(self, i, op, st):
        """(known bits, of 8 or 16)"""
        if op.type == IMM:
            return ((1 << 8 * op.size) - 1, op.imm & ((1 << 8 * op.size) - 1), None)
        if op.type == REG:
            n = i.reg_name(op.reg)
            if n in LOW:
                v = st.r[LOW[n]]
                return (v[0] & 255, v[1] & 255, None)
            if n in HIGH:
                v = st.r[HIGH[n]]
                return (v[0] >> 8, v[1] >> 8, None)
            if n in REGS:
                return st.r[n]
            return const(self.g.segment(self.f_now, n)) if n in ('cs', 'ss') else TOP
        cell = self.g.cell(self.f_now, i, op)
        if cell and cell in self.cells:
            self.cell_readers.setdefault(cell, set()).add(self.f_now)
            v = self.cells[cell]
            return v if v[0] == 0xFFFF else TOP
        return TOP

    def put(self, i, op, st, v):
        if op.type != REG:
            return
        n = i.reg_name(op.reg)
        if n in LOW:
            o = st.r[LOW[n]]
            st.r[LOW[n]] = (o[0] & 0xFF00 | v[0] & 255, o[1] & 0xFF00 | v[1] & v[0] & 255, None)
        elif n in HIGH:
            o = st.r[HIGH[n]]
            st.r[HIGH[n]] = (o[0] & 255 | (v[0] & 255) << 8, o[1] & 255 | (v[1] & v[0] & 255) << 8, None)
        elif n in REGS:
            st.r[n] = v

    def step(self, f, a, i, st, work, reach):
        self.f_now = f
        m, ops, r = i.mnemonic, i.operands, st.r
        op = m.split()[-1]
        if m == 'mov':
            v = self.get(i, ops[1], st)
            cell = self.g.cell(f, i, ops[0]) if ops[0].type == MEM else None
            if cell:
                v = (v[0], v[1], None)
                n = join(self.cells[cell], v) if cell in self.cells else v
                if self.cells.get(cell) != n:
                    self.cells[cell] = n
                    work.extend(u for u in self.cell_readers.get(cell, ()) if u not in work)
            if ops[0].type == REG and i.reg_name(ops[0].reg) == 'sp':
                assert f == self.g.main
                st.s = []
            self.put(i, ops[0], st, v)
        elif m == 'push':
            st.s.append(self.get(i, ops[0], st))
        elif m == 'pop':
            v = st.s.pop()
            self.put(i, ops[0], st, v)
        elif m == 'pushf':
            st.s.append(TOP)
        elif m == 'popf':
            st.s.pop()
        elif m == 'pushaw':
            st.s += [r['ax'], r['cx'], r['dx'], r['bx'], TOP, r['bp'], r['si'], r['di']]
        elif m == 'popaw':
            for k in ('di', 'si', 'bp', None, 'bx', 'dx', 'cx', 'ax'):
                v = st.s.pop()
                if k:
                    r[k] = v
        elif m == 'xchg':
            x, y = self.get(i, ops[0], st), self.get(i, ops[1], st)
            self.put(i, ops[0], st, y)
            self.put(i, ops[1], st, x)
        elif m in ('add', 'sub', 'inc', 'dec', 'and', 'or', 'xor', 'not', 'neg', 'shl', 'shr', 'sar', 'adc', 'sbb'):
            x = self.get(i, ops[0], st)
            bits = 255 if ops[0].size == 1 else 0xFFFF
            y = self.get(i, ops[1], st) if len(ops) > 1 else (bits, 1, None)
            if bits == 255:
                x, y = (x[0] | 0xFF00, x[1], None), (y[0] | 0xFF00, y[1], None)
            if m in ('xor', 'sub') and len(ops) > 1 and ops[1].type == REG and ops[0].type == REG and ops[0].reg == ops[1].reg:
                v = const(0)
            elif m in ('add', 'inc'):
                v = add(x, y)
            elif m in ('sub', 'dec'):
                v = add(x, inv(y), 1)
            elif m == 'neg':
                v = add(const(0), inv(x), 1)
            elif m == 'and':
                one, zero = x[1] & y[1], (x[0] & ~x[1]) | (y[0] & ~y[1])
                v = (one | zero, one, None)
            elif m == 'or':
                one, zero = x[1] | y[1], (x[0] & ~x[1]) & (y[0] & ~y[1])
                v = (one | zero, one, None)
            elif m == 'xor':
                k = x[0] & y[0]
                v = (k, (x[1] ^ y[1]) & k, None)
            elif m == 'not':
                v = inv(x)
            elif m in ('shl', 'shr') and ops[1].type == IMM:
                n = ops[1].imm & 31
                if m == 'shl':
                    v = (((x[0] << n) | ((1 << n) - 1)) & 0xFFFF, (x[1] << n) & 0xFFFF, None)
                else:
                    x = (x[0], x[1], None)
                    v = ((x[0] >> n) | (0xFFFF & ~(0xFFFF >> n)), x[1] >> n, None)
            else:
                v = TOP
            v = (v[0] & 0xFFFF & (bits if bits == 255 else 0xFFFF), v[1] & v[0] & bits, None)
            self.put(i, ops[0], st, v)
        elif m in ('cbw', 'cwde'):
            v = r['ax']
            r['ax'] = (v[0] & 255 | (0xFF00 if v[0] & 128 else 0), v[1] & 255 | (0xFF00 if v[0] & v[1] & 128 else 0), None)
        elif m in ('loop', 'loope'):
            r['cx'] = add(r['cx'], const(0xFFFF))
        elif op[:4] in ('lods', 'stos', 'movs') and op[-1] in 'bw':
            step_ = 2 if op[-1] == 'w' else 1
            rep = m.startswith('rep ')
            for k in (('si',) if op[:4] == 'lods' else ('di',) if op[:4] == 'stos' else ('si', 'di')):
                if rep or self.g.backwards(f):
                    r[k] = (r[k][0] & (step_ - 1), r[k][1] & (step_ - 1), None)
                else:
                    r[k] = add(r[k], const(step_))
            if rep:
                r['cx'] = const(0)
            if op[:4] == 'lods':
                r['ax'] = TOP if step_ == 2 else (r['ax'][0] & 0xFF00, r['ax'][1] & 0xFF00, None)
        else:
            for w in self.writes(i):
                if w in WHOLE:
                    k = WHOLE[w]
                    if w in LOW:
                        r[k] = (r[k][0] & 0xFF00, r[k][1] & 0xFF00, None)
                    elif w in HIGH:
                        r[k] = (r[k][0] & 255, r[k][1] & 255, None)
                    else:
                        r[k] = TOP

    # ---- what an instruction reads and writes; whole registers as halves ----
    @staticmethod
    def halves(n):
        return (n,) if n in LOW or n in HIGH else HALVES.get(n, ())

    def address(self, i, op):
        out = set()
        for x in (op.mem.base, op.mem.index):
            if x:
                out |= set(self.halves(i.reg_name(x)))
        seg = i.reg_name(op.mem.segment) if op.mem.segment else 'ds'
        assert op.mem.segment or not op.mem.base or i.reg_name(op.mem.base) != 'bp', hex(i.address)
        if seg in ('ds', 'es'):
            out.add(seg)
        return out

    def writes(self, i):
        k = self.known_writes.get(id(i))
        if k is None:
            k = self.known_writes[id(i)] = frozenset(self.writes_(i))
        return k

    def writes_(self, i):
        m, ops = i.mnemonic, i.operands
        op = m.split()[-1]
        if m in ('mul', 'imul', 'div', 'idiv') and len(ops) == 1:
            return {'al', 'ah'} | ({'dl', 'dh'} if ops[0].size == 2 else set())
        if m in ('cbw', 'cwde'):
            return {'ah'}
        if m in ('cwd', 'cdq'):
            return {'dl', 'dh'}
        if m == 'xlatb':
            return {'al'}
        if op[:4] in ('lods', 'stos', 'movs') and op[-1] in 'bw' and m[:3] != 'mov':
            pass
        if m.startswith('rep ') or op in ('lodsb', 'lodsw', 'stosb', 'stosw', 'movsb', 'movsw'):
            w = {'si'} if op[:4] == 'lods' else {'di'} if op[:4] == 'stos' else {'si', 'di'}
            if m.startswith('rep '):
                w |= {'cl', 'ch'}
            if op[:4] == 'lods':
                w |= {'al'} | ({'ah'} if op[-1] == 'w' else set())
            return w
        if m in ('loop', 'loope'):
            return {'cl', 'ch'}
        if m in ('cmp', 'test', 'jcxz', 'out', 'push', 'pushf', 'pushaw') or not ops:
            return set()
        if m == 'xchg':
            return {h for o in ops if o.type == REG for h in self.halves(i.reg_name(o.reg))}
        if ops[0].type == REG:
            return set(self.halves(i.reg_name(ops[0].reg)))
        return set()

    def reads(self, i):
        k = self.known_reads.get(id(i))
        if k is None:
            k = self.known_reads[id(i)] = frozenset(self.reads_(i))
        return k

    def reads_(self, i):
        """Of an instruction whose results are wanted: registers and flags."""
        m, ops, out = i.mnemonic, i.operands, set()
        op = m.split()[-1]
        for k, o in enumerate(ops):
            if o.type == MEM and m[:4] not in ('lods', 'stos', 'movs', 'xlat') and not m.startswith('rep '):
                out |= self.address(i, o)
        if m.startswith('rep ') or op in ('lodsb', 'lodsw', 'stosb', 'stosw', 'movsb', 'movsw'):
            if op[:4] in ('lods', 'movs'):
                out.add('si')
                if self.g.string_segment(i) == 'ds':
                    out.add('ds')
            if op[:4] in ('stos', 'movs'):
                out |= {'di', 'es'}
            if op[:4] == 'stos':
                out |= {'al'} | ({'ah'} if op[-1] == 'w' else set())
            if m.startswith('rep '):
                out |= {'cl', 'ch'}
            if self.g.segment_override(i) == 'es':
                out.add('es')
            return out
        if m in ('mul', 'imul', 'div', 'idiv') and len(ops) == 1:
            out |= {'al'}
            if ops[0].size == 2 or m in ('div', 'idiv'):
                out |= {'ah'}
            if ops[0].size == 2 and m in ('div', 'idiv'):
                out |= {'dl', 'dh'}
        if m in ('cbw', 'cwde'):
            return {'al'}
        if m in ('cwd', 'cdq'):
            return {'ah'}
        if m == 'xlatb':
            return {'al', 'bl', 'bh', 'ds'}
        if m in ('loop', 'loope', 'jcxz'):
            out |= {'cl', 'ch'}
        same = len(ops) == 2 and m in ('xor', 'sub') and ops[0].type == REG and ops[1].type == REG and ops[0].reg == ops[1].reg
        for k, o in enumerate(ops):
            if o.type == REG and not same and not (k == 0 and m in ('mov', 'pop') or k == 0 and m == 'imul' and len(ops) == 3):
                out |= set(self.halves(i.reg_name(o.reg)))
        return out

    def known(self, st, h):
        """A register's half that is a number here."""
        v = st.r[WHOLE[h]]
        m = 255 if h in LOW else 0xFF00 if h in HIGH else 0xFFFF
        return v[0] & m == m

    # ---- liveness ----
    def liveness(self):
        g = self.g
        self.need = {f: frozenset() for f in g.funcs}      # what a function reads of its caller's
        users = self.callers
        work = [f for f in g.funcs if f in self.before]
        while work:
            f = work.pop()
            grown = self.live_in(f)
            for t in grown:                          # callees whose results are wanted now
                if t not in work:
                    work.append(t)
            new = frozenset(x for x in self.live[f][f[1]] if x in WHOLE)
            if new != self.need[f]:
                self.need[f] = new
                work.extend(u for u in users.get(f, ()) if u not in work)

    def changed(self, t):
        """Registers a function does not leave as they were."""
        return {r for r in REGS if self.exit.get(t) is None or self.exit[t][r][2] != r}

    def live_in(self, f):
        g, code, before = self.g, self.g.funcs[f], self.before[f]
        live = self.live[f]
        grown = set()
        for a in before:
            live.setdefault(a, frozenset())
        order = sorted(before, reverse=True)
        again = True
        while again:
            again = False
            for a in order:
                i, st = code[a], before[a]
                nx, leaves = g.succ(f, a, i)
                after = set().union(*[live.get(n, ()) for n in nx]) if nx else set()
                if leaves:
                    after |= self.wanted[f]
                now = self.transfer(f, a, i, st, after, leaves, grown)
                fast = g.fast.get((f[0], a))
                if fast:
                    if fast.leaves:
                        now |= self.wanted[f]
                    now |= {h for r in fast.reads for h in self.halves(r)}
                extra = g.reads_at(f, a)
                if extra:
                    now |= set(extra)
                now = frozenset(now | live[a])
                if now != live[a]:
                    live[a], again = now, True
        return grown

    def want(self, t, what, grown):
        if not what <= self.wanted[t]:
            self.wanted[t] |= what
            grown.add(t)

    def after_of(self, f, a, i):
        nx, leaves = self.g.succ(f, a, i)
        after = set().union(*[self.live[f].get(n, ()) for n in nx]) if nx else set()
        return after | self.wanted[f] if leaves else after

    def transfer(self, f, a, i, st, after, leaves, grown):
        g, m, ops = self.g, i.mnemonic, i.operands
        depth = len(st.s)
        now = set(after)
        read = lambda hs: {h for h in hs if h not in WHOLE or not self.known(st, h)}
        if m in ('ret', 'retf', 'iret'):
            return read(now)
        if g.is_call(i) or (leaves and m == 'jmp'):
            s = g.site(f, a, i, st, self)
            if s.restart is not None:
                return read(h for h in self.live[g.main].get(s.restart, ()) if h in WHOLE)
            if s.hook is not None:
                r, w = g.hook_effect(s.hook, s.state)
                now -= {h for x in w for h in (self.halves(x) if x in WHOLE else (x,))}
                return now | {h for x in r for h in self.halves(x) if not self.known(s.state, h)}
            stays, uses = set(), set()
            for t in s.targets:
                if t not in g.funcs:                 # a hook in a table
                    r, w = g.hook_effect(t[1], None)
                    ch, n = {WHOLE[x] for x in w if x in WHOLE}, {h for x in r for h in self.halves(x)}
                elif self.exit.get(t) is None:
                    continue
                else:
                    ch, n = self.changed(t), self.need[t]
                if s.kept_bp is not None:
                    ch = ch - {'bp'}
                out = {h for h in now if h in FLAGS or h in WHOLE and WHOLE[h] in ch}
                if t in g.funcs:
                    self.want(t, out, grown)
                stays |= now - out                   # by this one it stays the caller's
                uses |= n
            uses = {h for h in uses if not self.known(s.state, h)}
            where = self.address(i, ops[0]) if ops[0].type == MEM and not s.direct else set()      # of the word that says where to
            return stays - set(FLAGS) | uses | read(where)            # what stays is wanted in its variable, though it is known here: later, where ways meet, it may not be
        if m in ('push', 'pushf', 'pushaw'):
            pairs = []
            if m == 'pushf':
                gone = {('l', depth), ('h', depth)}
                return now - gone | (set(FLAGS) if now & gone else set())
            if m == 'pushaw':
                pairs = [(k, depth + n) for n, k in enumerate(('ax', 'cx', 'dx', 'bx', None, 'bp', 'si', 'di')) if k]
            elif ops[0].type == REG and i.reg_name(ops[0].reg) in REGS:
                pairs = [(i.reg_name(ops[0].reg), depth)]
            else:
                gone = {('l', depth), ('h', depth)}
                return now - gone | (read(self.address(i, ops[0])) if ops[0].type == MEM and now & gone else set())
            add_ = set()
            for k, d in pairs:
                for n, half in enumerate('lh'):
                    if (half, d) in now:
                        now.discard((half, d))
                        add_.add(HALVES[k][min(n, len(HALVES[k]) - 1)])
            now -= {(h, d) for h in 'lh' for d in range(depth, depth + 8)}
            return now | read(add_)
        if m in ('pop', 'popf', 'popaw'):
            if m == 'popf':
                hit = now & set(FLAGS)
                return now - set(FLAGS) | ({('l', depth - 1), ('h', depth - 1)} if hit else set())
            if m == 'popaw':
                pairs = [(k, depth - 1 - n) for n, k in enumerate(('di', 'si', 'bp', None, 'bx', 'dx', 'cx', 'ax')) if k]
            elif ops[0].type == REG:
                pairs = [(i.reg_name(ops[0].reg), depth - 1)]
            else:
                return now | read(self.address(i, ops[0])) | self.slot(st, depth - 1)
            add_ = set()
            for k, d in pairs:
                hs = HALVES[k]
                for n, half in enumerate('lh'):
                    if hs[min(n, len(hs) - 1)] in now:
                        add_.add((half, d))
                        mask = 255 if half == 'l' else 0xFF00
                        if st.s[d][0] & mask == mask:
                            add_.discard((half, d))
            for k, d in pairs:
                now -= set(HALVES[k])
            return now | add_
        effect = g.effect(i)
        w = self.writes(i)
        goes = m[0] == 'j' or m.startswith('loop')            # what decides the way is always wanted
        if not effect and not goes and not (now & w) and not (now & g.flags_may(i)):
            return now
        if m == 'mov' and ops[0].type == REG and ops[1].type == REG and ops[0].size == 2 and i.reg_name(ops[1].reg) in REGS and i.reg_name(ops[0].reg) in REGS:
            d, s_ = HALVES[i.reg_name(ops[0].reg)], HALVES[i.reg_name(ops[1].reg)]
            if len(d) == 2 and len(s_) == 2:
                return now - set(d) | read({s_[k] for k in (0, 1) if d[k] in now})
        now -= w | set(g.flags_set(i))
        return now | read(self.reads(i)) | set(g.reads_flags(i))

    def slot(self, st, d):
        return {(h, d) for h, mask in (('l', 255), ('h', 0xFF00)) if st.s[d][0] & mask != mask}

    def dead(self, f, a, i):
        """Nobody wants anything of what it does."""
        g, m = self.g, i.mnemonic
        if g.is_call(i) or g.effect(i) or m in ('ret', 'retf', 'iret') or m[0] == 'j' or m.startswith('loop'):
            return False
        after, depth = self.after_of(f, a, i), len(self.before[f][a].s)
        if m in ('push', 'pushf'):
            return not after & {('l', depth), ('h', depth)}
        if m == 'pushaw':
            return not after & {(h, d) for h in 'lh' for d in range(depth, depth + 8)}
        if m == 'popaw':
            return not after & {h for r in REGS[:7] for h in HALVES[r]}
        if m == 'pop':
            return i.operands[0].type == REG and not after & set(self.halves(i.reg_name(i.operands[0].reg)))
        if m == 'popf':
            return not after & set(FLAGS)
        return not after & (self.writes(i) | g.flags_may(i))
