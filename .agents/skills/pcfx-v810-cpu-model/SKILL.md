---
name: pcfx-v810-cpu-model
description: The exact V810 CPU model as the hardware-fitted pcfxemu implements it - instruction encoding, per-opcode costs, the 1 KB direct-mapped icache and its 4-word miss burst, the 2 KiB DRAM page and posted stores, flag-ready and load-address waits, load/store/OUT pairing, KING KRAM write modeling, and the limits where retail measurements disagree. Use to explain profiler costs, compare code shapes, read disassembly, or investigate a hardware/profiler mismatch.
---

# The V810 machine model (as pcfxemu implements it)

Everything the profiler prints comes from this source. If you understand the model
below you can **hand-compute** a loop's cycle cost, predict the profiler's numbers,
and — most importantly — **verify any claim about this CPU yourself** instead of
trusting memory or another model's guess.

## 1. Sources of truth, in order

| # | Source | What it gives you | Path |
|---|---|---|---|
| 1 | **pcfxemu CPU core** | the cycle model the profiler measures, fitted to console captures (FE_game hwtest3..6, DIAG12, hwtest page 11..13, 2026-11/12) | `vendor/pcfxemu/mednafen/hw_cpu/v810/v810_cpu.c` (timing comments ~line 286..600), `v810_oploop.inc`, `v810_opt.h` |
| 2 | **pcfxemu bus/DRAM model** | 2 KiB page, posted stores, once-a-line bus hold, I/O write queue | `vendor/pcfxemu/shell/emu/core.c` (`RAMLPCHECK`, `RAM_Store`, `BusHold*`, ~line 125..560) |
| 3 | **fit constants** | the fitted defaults, each overridable by `PCFXEMU_FIT_<NAME>` | `vendor/pcfxemu/mednafen/pcfx/pcfx_env.c` |
| 4 | **V810 user manual** | encoding, instruction semantics, cache control | `docs/v810-cpu-doc.pdf` (instruction set = chapter 5) |
| 5 | **the profiler itself** | what is actually happening in *your* program | [pcfx-v810-profiling] |

The reference emulator is the hardware-tested pcfxemu (`~/Documents/DEV/DoomPCFX/pcfxemu`,
pinned here as `vendor/pcfxemu`; this text matches commit 287b8c1). Its timing comments
cite the console capture each constant was fitted to. When the manual's Table 5-11 and
the emulator disagree about cycles, the emulator wins **for profiler purposes**, and its
fitted values are the best console evidence there is; the manual wins for semantics.
Fitted is still not proven for every code shape: keep a console check for anything
that depends on a single clock.

## 2. Instruction encoding — enough to read disassembly

All V810 instructions are 16-bit (or a 16-bit opcode plus a 16-bit immediate
word). The opcode is **bits 15..9** of the first halfword (`tmpop >> 9` in
`v810_oploop.inc`). The exact opcode map is `v810_opt.h`:

```
MOV 0x00  ADD 0x01  SUB 0x02  CMP 0x03  SHL 0x04  SHR 0x05  JMP 0x06  SAR 0x07
MUL 0x08  DIV 0x09  MULU 0x0A DIVU 0x0B  OR 0x0C   AND 0x0D  XOR 0x0E  NOT 0x0F
MOV_I 0x10 ADD_I 0x11 SETF 0x12 CMP_I 0x13 SHL_I 0x14 SHR_I 0x15 EI 0x16 SAR_I 0x17
...        MOVEA 0x28 ADDI 0x29 JR 0x2A JAL 0x2B ORI 0x2C ANDI 0x2D XORI 0x2E MOVHI 0x2F
LD_B 0x30 LD_H 0x31 LD_W 0x33 ST_B 0x34 ST_H 0x35 ST_W 0x37 IN_B 0x38 IN_H 0x39
CAXI 0x3A IN_W 0x3B OUT_B 0x3C OUT_H 0x3D FPP 0x3E OUT_W 0x3F
branches: BV 0x40 BL 0x41 BE 0x42 BNH 0x43 BN 0x44 BR 0x45 BLT 0x46 BLE 0x47
           BNV 0x48 BNL 0x49 BNE 0x4A BH 0x4B BP 0x4C NOP 0x4D BGE 0x4E BGT 0x4F
```

The mode table (`addr_mode[]` in `v810_opt.h`) says how many halfwords and which
field layout each opcode has — modes I (reg-reg), II (reg-imm5), III (branch
displacement), V/VI (16-bit immediate in a second halfword), IV (24-bit
immediate). A disassembly tool (`v810-objdump`) prints all of this; use it when
the compiler generated something surprising.

## 3. The instruction fetch path and the 1 KB icache

Instruction fetches go through `V810_RDOP` → `V810_RDCACHE` (`v810_cpu.c`, ~line 440).
The cache is **on in every homebrew** — `crt0.S` runs `ldsr 2,chcw`.

- **128 entries × 8 bytes = 1 KB**, direct-mapped: `CI = (addr >> 3) & 0x7F`, two
  4-byte subblocks `SBI = (addr & 4) >> 2`, tag `addr >> 10`. Two hot functions whose
  addresses are congruent mod 1 KB evict each other on every call, however much of the
  cache is "free". The profiler's `miss(tag)` is this.
- **A miss is a 4-word burst, not a line refill** (FE_game hwtest5 page 1, console
  2026-12-12): it fetches the missed word **and the 3 words after it** (16 bytes from the
  target, not line-aligned, across entries), each into its own subblock, whether they run
  or not. The first word arrives `FILL_LAT` = **11 clk** after the request (+3 if the
  DRAM page changes, §4), each later word **1 clk** after the one before, and the CPU runs
  each word as it arrives. A hit on a word whose burst is still in flight waits for it.
  A burst that lands in an entry with another tag invalidates that entry's other
  subblock.
- **A miss at a halfword-unaligned address** (`addr & 2`, i.e. a branch into the second
  half of a word) fills **two** bursts, 8 words (hwtest6 page 5).
- No fetch-ahead by default (`FILL_AHEAD 0`): straight-line code that runs off cached
  lines pays a new burst every 4 words, ~10–11 clk per 4 words (hwtest5 (c): 10.3 clk per
  4 words of nops). Cold sequential code costs about 2.6–2.8 clk per 32-bit word on top
  of its instructions.
- **Taken-branch target alignment**: with the cache on, a taken branch to a **4n+2**
  address costs **+1 only if the instruction there is 32-bit** (formats IV–VII: `movea`,
  `movhi`, `ld/st`, `jr/jal`, `addi`, `ori` …, opcode ≥ 0x28). A 16-bit instruction at
  4n+2 costs nothing. (The old "odd-halfword target +1" rule is wrong: it overcharged
  16-bit targets.) Put a 16-bit instruction first at a 4n+2 target, or align 32-bit
  targets to 4.
- **Cache off** (rare: BIOS, handlers that turn it off): a 4-word prefetch queue fed at
  2 clk a word while the bus is free; a word fetched right after a RAM load/store or an
  I/O access waits 1 clk more. Not a mode to run game code in.
- `CacheClear` wraps past entry 127 to 0 (hwtest4 page 2); dump/restore take a fixed
  1840 / 824 clk per LDSR whatever the memory does (hwtest page 12).

## 4. Main RAM: one open 2 KiB page, posted stores, a once-a-line hold

`shell/emu/core.c` (`RAMLPCHECK`, `RAM_Store`), fitted to DIAG12 K16/K17 and hwtest page 11:

- **One globally open page, 2 KiB.** Any main-RAM access (`0x00000000..0x001FFFFF`)
  outside it costs **+3 clk**. Instruction bursts, loads and stores all share it, so a
  refill after a data access in another page pays it too.
- **Stores are posted** into a **two-deep** queue: the CPU goes on while a write holds
  the DRAM for 2 clk (+3 with a page change). A store waits only for the write *before
  the last one*. A store also moves the open page.
- **A load that finds a write in flight waits for it, plus a 2-clk turnaround**
  (K17: `st X; ld X` 8.0 clk vs `ld X; ld X` 5.0). Group stores and loads; a load right
  behind a store is the expensive order.
- **An I/O cycle** (KING/VDC/Tetsu ports, the timer) waits until the posted RAM writes
  have drained. A KING-bus read right after a RAM or system-board access costs 3 more
  (`PCFX_KSWITCH_R`); a timer read is 4 clk; an I/O read waits for queued I/O writes.
- **Once-a-line bus hold** (`docs/BUS_HOLD_MODEL.md`): ~22 clk at KING line position
  ~1115 of 1365, every line, display or vblank (read as DRAM refresh — an inference from
  timing, not a documented fact). It holds DRAM-side stores, cache refills / cache-off
  fetches, timer reads and KING-bus read returns (mask 0x14C), and **a hold closes the
  open DRAM page**: the next RAM access after it pays +3. A loop that touches the bus
  every pass phase-locks to it.
- Consequences, all measured in this workspace:
  - `colormap[tex[t]]` with tex and colormap in different 2 KiB pages flips the page
    twice per pixel (+6/pixel).
  - Walking two arrays >2 KiB apart in one loop ping-pongs every iteration.
  - A hot function straddling a 2 KiB boundary refills across pages on every miss —
    the profiler's `code-refill ... after-CODE (align-addressable)`.
  - `after-DATA ... (ping-pong, unfixable)`: code fetch after a data access; no code
    alignment fixes a data pattern that leaves the page open elsewhere.

## 5. Per-opcode cycle costs

From `v810_oploop.inc`. `ADDCLOCK(n)` at each op is the **base**; the waits in §6/§7
add to it.

| Instruction | Base clk | Notes (console source in the code comment) |
|---|---|---|
| MOV, ADD, SUB, CMP, OR, AND, XOR, NOT, shifts, all reg/imm5 forms | **1** | |
| MOVEA, ADDI, ORI, ANDI, XORI, MOVHI | **1** | |
| SETF | **1** | **no flag wait**; the first SETF after a taken branch +1 (hwtest6 p3) |
| STSR | **1** | from PSW: waits for the flags, 1 clk less than a Bcond |
| LDSR | **1** | PSW 11, CHCW 17, ADTRE 15, EIPSW 3 |
| NOP, HALT, EI, DI | **1** | |
| LD.B, LD.H, LD.W (main RAM, 32-bit bus) | **1** | +1 after a load, +2 otherwise, 0 right after MUL/DIV/FPP; plus the base-register wait (§7) |
| LD.W on a 16-bit region | **1** | +3 after a load, +4 otherwise |
| ST.B, ST.H, ST.W | **1** | +1 after **any** store, whatever its width (hwtest4 p3); then the posted-write queue (§4) |
| IN.B, IN.H, IN.W | **3** | + the I/O bus costs (§4, [pcfx-king-framebuffer]); IN.W 5 on a 16-bit port |
| OUT.B, OUT.H | **1** | +1 after the same OUT; then the I/O write queue / KRAM latch |
| OUT.W | **1** | +1 (32-bit) / +3 (16-bit port) after an OUT.W |
| Bcond | **taken 3, not taken 1** | waits for the flags first (§7) |
| BR, JR, JAL, JMP | **3** | **1** when it starts the very clock a DIV/DIVU ends (hwtest5 p1 b) |
| RETI | **9** | +36 if cache on and the interrupt handler touched main RAM (`irq_post`); I/O-only handlers do not pay it |
| TRAP | **15** | a reserved-operand/overflow trap +26 |
| CAXI | **20** | hwtest4 p3 |
| MUL, MULU | **13** | r30 = high word; breaks the load chain |
| DIVU | **37** | every non-zero operand pair, no early-out (hwtest6 p10) |
| DIV | **39** | **12** when the divisor is +1 or −1 (hwtest6 p10) |
| FPP | 1 + sub-op | ADDF.S 21, MULF.S 25 (9 with a zero operand); keep out of hot code ([pcfx-fixed-point]) |

## 6. The load/store/OUT pairing chain

One global `lastop` records the kind of the previous memory-ish instruction:

- **Load after load +1, load after anything else +2.** Four loads back to back pay
  +2, +1, +1, +1.
- **Store after any store +1**, otherwise +0 (the manual's "same instruction" note is
  wrong on the console: `st.b; st.h` pairs like `st.w; st.w`).
- **OUT after the same OUT width +1**, otherwise +0.
- **MUL/DIV/FPP set `lastop = -1`**: a load right after them pays no issue penalty.

## 7. Waits for flags and for a load's base register

`v810_cpu.c` ~line 293 (fitted to FE_game hwtest4 page 3, console 2026-12-12) and the
`V810_FLAG_WAIT` / `V810_AGEN_WAIT` macros in `v810_oploop.inc`. This replaced the old
"+2 when a flag reader *immediately* follows a flag writer" rule.

The replay (`tools/v810sim`) recomputes the load-address wait from the register writers in the trace and agrees with
the emulator on every load and store of a roam window (328,034 of them, 2026-12-13): the rule below is the one it uses.

**Flags are ready a fixed time after the writer ends**, not one instruction later:

| Flag writer | flags ready after it ends |
|---|---|
| ALU ops (ADD, SUB, CMP, AND, OR, XOR, NOT, ADD/CMP imm5, ADDI, ORI, ANDI, XORI) | **2 clk** |
| shifts (SHL/SHR/SAR, reg and imm), MUL, MULU | **3 clk** |
| CMPF.S | 7 clk |
| CAXI, LDSR | 0 |
| DIV, DIVU, other FPU ops | 2 (not measured) |

A **Bcond waits** until then; **STSR PSW** waits 1 clk less; **SETF does not wait**.
Which ops write flags is `op_writes_flags[]` (MOV, MOVEA, MOVHI, loads, stores, IN,
OUT, JAL, JR, NOP do not).

So `cmp; bne` costs 1 + **2** wait + branch, `cmp; nop; bne` costs 1 + 1 + **1** + branch
(same total: console 3.9 clk both), `cmp; nop; nop; bne` no wait. **One flag-neutral
instruction between compare and branch does not save a clock by itself — it is free
work**: put up to 2 clk (3 after a shift) of *useful* flag-neutral work there (a load for
the next iteration, an address, a store) and the branch's wait disappears.

**A load's base register** (also its address register for `ld.*`) is ready **3 clk
after the instruction that wrote it ends, 4 after a load wrote it**. The model tracks
the last two registers written. Console (hwtest4 p3): `add 0,r22; ld.w 0[r22]` 7.1 clk,
`ld.w 0[r20],r13; ld.w 0[r13]` 8.3 clk. Pointer chasing (`p = p->next; x = p->v`) pays
3–4 clk per link; compute the next address early, or load independent data in between.
Stores' and I/O instructions' base registers do not wait (as measured so far).

**Register-to-register ALU dependencies do not stall** (`ld; add` using the loaded
register 4.1 clk vs 3.9 — inside the noise). Only flags and load addresses wait.

## 8. Hand-computing a loop — worked example

Take the span-kernel pattern from [pcfx-v810-performance] and the active renderer source:

```c
while (count--) {
    unsigned texel = ((pos >> 5) & 0x07e0) | (pos >> 27);
    out_h(0x604, cmap[src[texel]]);
    pos += step;
}
```

The compiled code shape (measured with the old v810-gcc; clang's is similar) is roughly (16-bit opcodes, no icache/DRAM
misses, no flag stall yet):

```asm
        srl     5, r2, r3      ; 1
        andi    0x07e0, r3, r3 ; 1
        srl     27, r2, r4     ; 1
        or      r3, r4, r4     ; 1
        ld.b    0[r5], r4      ; 3   (after `or` = +2; r5 = src, written long ago: no base wait)
        ld.h    0[r4], r4      ; 2+4 (after ld.b = +1, and r4 is its base, written by a load: +4 base wait)
        ...
```

Run the actual loop under `pcfx-headless-prof` and the per-opcode CPI column
will show `LD_B`/`LD_H` around 3.0 (more where the address comes from a register just
written) and `OUT_H` around 2 when the compiler emits back-to-back OUTs — §5–§7. A
loaded value used by the next ALU op costs nothing extra; a loaded value used as the
*next load's address* waits.
**The procedure to resolve any doubt:**

1. Write the loop in C, build, disassemble with `v810-objdump -d game.elf`.
2. Sum the base costs from §5 for each instruction.
3. Add §6 pairings for every LD-after-X and OUT-after-OUT you see.
4. Add §7 waits: a Bcond/STSR PSW within 2 clk (3 after a shift) of a flag writer, and
   a load whose base register was written within 3 clk (4 after a load).
5. Compare with the profiler's per-opcode `%cyc` and the loop's CPI. If the
   profiler shows more, the difference is DRAM page changes (§4) and icache
   misses (§3) — the profile report tells you which.

## 9. What the model is and is not

The profiler reports the emulator's CPU and device-cycle models. It is not a complete
retail-hardware bus-arbitration model, and a profiler estimate is not a substitute for
measuring a hardware-bound renderer.

- **KING KRAM writes:** `vendor/pcfxemu/mednafen/pcfx/king.c` models a write latch that
  releases the CPU until the halfword drains, plus an estimated display-microprogram
  contention cost. A separate 2026-10-14 retail-hardware probe measured cached dense
  writes at 530–533 ns/word, about 11.4 V810 clocks, with display work idle. The current
  emulator holds the latch 12 clk on an idle bank (`KING_KRAM_LATCH_RECOVERY` 8 after the
  4-clk grant dot, king.c; FE_game KRAM lab fit, 566 ns in the vertical blank; builds
  before 2026-11 used ~16), more while the BGs fetch from that bank.
  The direct probe is better isolated for its tested workload, but does not settle
  display-contended writes, exact READY timing, or every loop shape. Keep both facts
  visible; do not silently pick the emulator value as hardware truth. Protocol and
  source: `findings/king_write_test_20261014/README.md`,
  `findings/king_write_test_20261014/probes/king_write.c`, and
  `findings/hardware_results.txt`.
- **Other bus contention:** KING display fetches, VDC, and CD/SCSI interactions are not
  fully cycle-accurate against retail hardware. Moving work into an active transfer can
  change hardware timing even when the profiler does not predict the same change.
- **Sub-cycle races** between CPU writes and video-engine state remain outside this
  model.
- Anything about **hardware 3D** — there is none in a retail PC-FX.

The CPU model does include the flag-ready and load-address waits (§7, console hwtest4
p3), the 4-word icache burst (§3), the DRAM 2 KiB page (+3), posted stores and the
once-a-line hold (§4), and the load/store/OUT pairing (§6). Use those rules to explain profiler output. Compare hardware timing separately;
when the two disagree, report the tested setup and keep the discrepancy explicit.

## 10. Verifying a claim you are unsure about

Someone (a model, a forum, a blog) told you "X costs N cycles". Do not argue.
Do this:

```bash
grep -n "BEGIN_OP(X)" vendor/pcfxemu/mednafen/hw_cpu/v810/v810_oploop.inc
# read the ADDCLOCK() right below it; then check the pairing (§6) and
# flag-stall (§7) code around it; then check the icache/DRAM model (§3, §4).
```

Every number in this skill maps to a line of source. If the line says something
different from this skill, the source wins — file a fix for the skill.

## Related

[pcfx-v810-profiling] for reading the profiler's output against this model ·
[pcfx-v810-performance] for the cost model and the measured catalogue ·
[pcfx-fixed-point] for arithmetic costs · [pcfx-v810-performance] for hot loops
this model explains · [pcfx-optimize-loop] for the search loop built on these
numbers.
