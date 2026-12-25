#!/usr/bin/env python3
"""Generic 16-bit x86 recursive-descent function & hardware-I/O tracer (Capstone).

Takes any raw DOS/PC-98 .COM, flat binary, or EXEPACK-unpacked .EXE image, follows
direct CALL/JMP control flow from one or more entry offsets, and writes a JSON
summary of discovered functions, call graph, DOS/BIOS INT calls, and IN/OUT ports.

No game-specific tables or offsets.

Example:
  python3 tools/pc98/recomp/disasm_16.py NSG.EXE --entry 0x100 -o work/cfg.json
"""

import argparse
import collections
import json
import sys

try:
    from capstone import CS_ARCH_X86, CS_MODE_16, Cs, x86
except ImportError:
    Cs = None


def trace_16(data: bytes, entries: list[int], base: int = 0) -> dict:
    if Cs is None:
        raise RuntimeError("capstone is required (pip install capstone)")
    md = Cs(CS_ARCH_X86, CS_MODE_16)
    md.detail = True

    seen_insns = set()
    func_entries = set(e for e in entries if 0 <= e - base < len(data))
    work = collections.deque((e, e) for e in sorted(func_entries))
    calls = collections.defaultdict(set)
    ints = collections.defaultdict(set)
    ports = collections.defaultdict(set)
    indirect_calls = collections.defaultdict(list)
    insn_count = 0

    while work:
        addr, fn = work.popleft()
        off = addr - base
        if off < 0 or off >= len(data):
            continue
        while 0 <= off < len(data):
            cur = base + off
            if cur in seen_insns:
                break
            insns = list(md.disasm(data[off : min(len(data), off + 15)], cur, count=1))
            if not insns:
                break
            ins = insns[0]
            seen_insns.add(cur)
            insn_count += 1
            mn = ins.mnemonic
            ops = ins.operands

            if mn == "int" and ops and ops[0].type == x86.X86_OP_IMM:
                ints[f"0x{ops[0].imm & 0xFF:02x}"].add(f"0x{fn:04x}")
            elif mn in ("in", "out") and ops:
                port_op = ops[1] if mn == "in" and len(ops) >= 2 else ops[0]
                if port_op.type == x86.X86_OP_IMM:
                    ports[f"{mn}:0x{port_op.imm & 0xFFFF:04x}"].add(f"0x{fn:04x}")

            if mn == "call":
                if ops and ops[0].type == x86.X86_OP_IMM:
                    tgt = ops[0].imm & 0xFFFF
                    if 0 <= tgt - base < len(data):
                        calls[f"0x{fn:04x}"].add(f"0x{tgt:04x}")
                        if tgt not in func_entries:
                            func_entries.add(tgt)
                            work.append((tgt, tgt))
                else:
                    indirect_calls[f"0x{fn:04x}"].append(f"0x{cur:04x}: {mn} {ins.op_str}")
            elif mn == "jmp":
                if ops and ops[0].type == x86.X86_OP_IMM:
                    tgt = ops[0].imm & 0xFFFF
                    if 0 <= tgt - base < len(data) and tgt not in seen_insns:
                        work.append((tgt, fn))
                break
            elif mn.startswith("j") or mn in ("loop", "loope", "loopne", "jcxz"):
                if ops and ops[0].type == x86.X86_OP_IMM:
                    tgt = ops[0].imm & 0xFFFF
                    if 0 <= tgt - base < len(data) and tgt not in seen_insns:
                        work.append((tgt, fn))
            elif mn in ("ret", "retf", "iret", "hlt"):
                break

            off += ins.size

    return {
        "size": len(data),
        "base": f"0x{base:04x}",
        "entries": [f"0x{e:04x}" for e in entries],
        "instructions_decoded": insn_count,
        "functions_found": len(func_entries),
        "functions": [f"0x{f:04x}" for f in sorted(func_entries)],
        "interrupts": {k: sorted(v) for k, v in sorted(ints.items())},
        "io_ports": {k: sorted(v) for k, v in sorted(ports.items())},
        "call_graph": {k: sorted(v) for k, v in sorted(calls.items())},
        "indirect_calls": dict(sorted(indirect_calls.items())),
    }


def main():
    ap = argparse.ArgumentParser(description="Generic 16-bit x86 recursive-descent tracer (Capstone)")
    ap.add_argument("binary", help="Flat binary, .COM, or EXEPACK-unpacked .EXE image")
    ap.add_argument("--entry", action="append", default=[], help="Entry offset (hex or dec, repeatable; default 0x0)")
    ap.add_argument("--base", default="0x0", help="Load offset base (default 0x0; use 0x100 for DOS .COM)")
    ap.add_argument("-o", "--out", help="Write JSON report to path")
    args = ap.parse_args()

    data = open(args.binary, "rb").read()
    base = int(args.base, 0)
    entries = [int(e, 0) for e in args.entry] if args.entry else [base]
    report = trace_16(data, entries, base=base)

    if args.out:
        with open(args.out, "w") as f:
            json.dump(report, f, indent=2)
    print(f"{args.binary}: {report['functions_found']} funcs, {report['instructions_decoded']} insns, "
          f"{len(report['interrupts'])} INTs, {len(report['io_ports'])} ports")
    if report["interrupts"]:
        print("  INTs:", ", ".join(report["interrupts"].keys()))
    if report["io_ports"]:
        print("  Ports:", ", ".join(list(report["io_ports"].keys())[:20]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
