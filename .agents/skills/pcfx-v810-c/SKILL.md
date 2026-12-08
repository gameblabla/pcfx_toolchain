---
name: pcfx-v810-c
description: Write and optimize ordinary C for the PC-FX V810 LLVM (clang) toolchain. Covers C integer promotions, signed and unsigned code generation, narrow loads, arithmetic, division, shifts, loops, helper calls, code-size and memory effects, and a reproducible compiler probe. Does not cover inline V810 assembly or .S files.
---

# Optimized C for the V810 (LLVM clang)

This module is for **ordinary C compiled by the toolkit's V810 LLVM clang** (`clang --target=v810-unknown-pcfx`, from `scripts/pcfx-toolchain.mk`). It does not teach
inline V810 assembly or `.S` programming. For handwritten assembly, use
`pcfx-v810-performance` and the V810 CPU manual.

The target is the V810 LLVM backend (it keeps the old v810-gcc calling convention and
`_` symbol prefix, so objects link with libgamefx). The old v810-gcc 4.9.4 is no longer
the toolchain; do not apply GCC-era codegen facts. Host-CPU intuition and advice for
the Virtual Boy or V830 are not substitutes for checking this compiler's output. Treat every code-shape statement below as a starting
point for the pinned compiler and flags, not a promise for every expression or build.

## 1. Before changing code

For performance work, read `pcfx-v810-profiling` first. Optimize the work that the
profile identifies, then compare clean builds and preserve output. A shorter assembly
listing is not automatically a faster frame: the V810 has a small instruction cache,
and PC-FX DRAM page changes and device traffic also matter. The cycle model and measured
catalogue are in `pcfx-v810-performance`.

The standard SDK C flags are:

```text
--target=v810-unknown-pcfx -O2 -Wall -std=gnu99 -mllvm -v810-sda-threshold=256
-mllvm -disable-loop-idiom-memset -mllvm -disable-loop-idiom-memcpy
```

They come from `scripts/pcfx-toolchain.mk` (`PCFX_CFLAGS`) and `scripts/pcfx-rules.mk`.
Inspect the flags in the actual build rather than assuming they match. For a first
code-generation look:

```sh
L=toolchain/v810-llvm/bin
$L/clang --target=v810-unknown-pcfx -O2 -mllvm -v810-sda-threshold=256 -S source.c -o build/source.v810.s
```

Inspect a linked binary as well when helpers, call overhead, or final placement matter:

```sh
$L/llvm-objdump -dr build/game.elf
$L/llvm-nm build/game.elf
```

`-S` shows what the compiler emitted for that translation unit. It does not show link-time
placement, the final library implementations, or cycles under PC-FX memory traffic.

## 2. The rule for signed and unsigned C

**Choose signedness for the value's meaning and range, not from a blanket speed rule.**
V810 signedness costs are operation-specific. These are three different questions:

1. What behavior does C require, including integer promotions and overflow rules?
2. What instruction sequence does this compiler emit for this expression?
3. What does the complete program's profile say is expensive?

Do not answer question 3 from question 2 alone.

### RAM loads: the real narrow-type advantage

V810 `LD.B` and `LD.H` sign-extend their byte or halfword into a 32-bit register. The compiler can
therefore use one load for a signed `int8_t`/`int16_t` read. For an unsigned RAM read, the compiler
commonly adds `ANDI 255` or `ANDI 65535` to clear the sign-extended upper bits. The
reproducible probe in `tests/codegen_probe.c` shows this with this toolchain.

That is a **load-and-conversion** difference. It does not mean unsigned arithmetic is
generally slower. I/O `IN.B` and `IN.H` are different: the CPU zero-extends their results,
so do not apply the RAM `LD.B`/`LD.H` rule to port reads.

If byte/halfword data is consumed repeatedly in a hot loop, consider widening it once
outside the loop or storing a wider representation. Only do so when memory use, input
format, DRAM page locality, and profiling support it. A wider table uses more of PC-FX's
2 MB main RAM and can change page behavior.

### Integer promotions and 8-/16-bit expressions

The V810's general registers and integer arithmetic are 32-bit. C's integer promotions
still apply: `int8_t`, `uint8_t`, `int16_t`, and `uint16_t` operands promote to `int` on
this target because 32-bit `int` can represent all their values. There is no general
8-bit or 16-bit ALU mode to make a narrow temporary intrinsically faster.

Narrow function arguments, loads, casts, and return values can need normalization. The
normalization depends on the expression and ABI boundary: in the included test, signed
16-bit arguments need sign-normalizing shifts before an addition, while unsigned
16-bit arguments use masks. That one case makes **unsigned** shorter. Other code shapes
can differ. Inspect the output; do not extrapolate a single example to all `char` or
`short` code.

For hot calculations, a 32-bit local often avoids repeatedly narrowing and widening
values. Keep a narrow type at storage or API boundaries when it expresses the format or
saves memory; widen at a deliberate boundary if the profile justifies it.

### 32-bit arithmetic, comparisons, shifts, and division

- Ordinary 32-bit add, subtract, and bitwise operations use word operations for either
  signedness. Signed overflow is undefined in C; use unsigned arithmetic when wraparound
  is part of the algorithm.
- Comparisons must preserve signed or unsigned ordering. The compiler emits different condition
  tests for signed and unsigned comparisons. For example, `(unsigned)y >= height` can be
  a compact bounds test that also rejects negative `y`, but use it only when that is the
  intended C behavior and `height` has the matching unsigned type.
- Right shift of a negative signed value is implementation-defined in C; this compiler
  uses arithmetic shift for signed values and logical shift for unsigned values. Use
  unsigned masks/shifts for bit-field manipulation. Do not use signed left shift where
  the C standard makes it undefined.
- The V810 has hardware signed `DIV` and unsigned `DIVU`. The V810 manual lists 38 clocks
  for `DIV` and 36 for `DIVU` in its no-hazard/cache-hit timing table. This small base
  difference is not grounds to change a value's meaning. Variable 32-bit division in the
  test compiles to the corresponding instruction; constant divisors may be strength-
  reduced. Check the actual expression and the linked symbols before asserting either.
- The V810 has signed and unsigned multiply instructions. For a function returning only
  the low 32 bits of a 32×32 product, the signed and unsigned C forms can compile to the
  same `MUL`, since those low bits are identical modulo 2^32. Current clang compiles a
  32×32-to-64 product `(int64_t)a * b` to **one `mul`/`mulu` plus `mov r30`** (the high
  word), and `>> 32` of it to just the high word — no `__muldi3` (the probe checks this;
  the old GCC called the helper, which is why older code has inline-asm `mul_hi`).

These rules do **not** make division cheap. Its documented latency is much higher than a
basic ALU operation. Avoid repeated division in hot loops when the profile shows it is a
cost, but do not replace it with a hand-derived approximation without a correctness test.

## 3. Common C patterns: avoid folklore

| Pattern | Use this reasoning |
|---|---|
| `uint8_t`/`uint16_t` array in a hot loop | Expect a zero-extension cost on RAM loads in many code shapes. Verify; consider widening or restructuring only after profiling. |
| Narrow loop accumulator | Accumulate in a 32-bit type when its range permits. This avoids repeatedly applying narrow-result semantics; confirm the emitted loop. |
| Signed versus unsigned counters | Pick the type whose range and comparisons match the logic. Signed and unsigned comparisons differ; do not change a type just to chase a condition mnemonic. |
| `x / constant` or `x % constant` | clang turns a compile-time constant divisor into a multiply-high + shifts (no `div`). A divisor that is only constant *per frame* (focal length, scale) still costs a 36–38 clk `div` each time: precompute a magic multiplier ([pcfx-fast-pixels] §4). |
| Variable `/` and `%` | V810 has `DIV`/`DIVU`; it is wrong to claim the CPU has no hardware divide. Check emitted code and zero-divisor/range assumptions. |
| 64-bit math or `float`/`double` | Often expands to runtime helpers or software floating point. Read `pcfx-fixed-point` and `pcfx-freestanding-runtime`; inspect the final ELF for helpers. |
| `memcpy`, `memset`, or a store/copy loop | clang's loop-idiom pass turns plain clear/copy loops into `memset`/`memcpy` **calls** (libgamefx's memset is bytewise). The toolkit rules disable it (`-mllvm -disable-loop-idiom-memset/-memcpy`); check `objdump | grep 'jal.*_mem'` if you build otherwise. |
| Pointer loop versus index loop | Let the compiler optimize clear C first. Compare the emitted code and benchmark; source spelling alone proves nothing. |
| `volatile` data | Reserve it for observable device/concurrency behavior. It can force repeated loads/stores and block useful optimization. Use SDK I/O APIs for hardware. |
| `restrict`, `inline`, unrolling, or branchless tricks | Use only when the contract is true, inspect the code-size/cache effect, and measure. These are not universal speed switches. |

Never use signed overflow as a wraparound trick. Never cast a pointer to a different
integer type just to force a load width without proving alignment, aliasing, and object
representation. C undefined behavior is not a stable optimization technique.

## 4. Helpers and the 64-bit boundary

The V810 is a 32-bit CPU. The danger is hidden work at widths or formats the core does
not handle directly: 64-bit division, `double` (soft-float `__muldf3` etc.), and
library calls the compiler synthesises. Widening 32×32→64 multiplies are native with
current clang (see the probe). `float` compiles to the V810's FPU instructions
(`mulf.s`, `addf.s`, `trnc.sw`) — legal but slow: never in hot code
([pcfx-fixed-point] §1). Check each source expression in the exact compiler build.

For a freestanding or size-constrained program, inspect the map and symbols as well as
the C assembly. `pcfx-freestanding-runtime` gives the audit procedure. Do not remove
libraries blindly: make the required runtime contract explicit, then prove it in the
linked output.

## 5. PC-FX performance still depends on memory and code shape

This is a C guide, so use the compiler before considering assembly:

1. Profile the real PC-FX workload with `pcfx-v810-profiling`.
2. Reduce unnecessary work and memory traffic first.
3. Inspect C compiler output for the hot functions and helper calls.
4. Check the V810 icache and PC-FX DRAM-page effects described by
   `pcfx-v810-performance`.
5. Make one C-level change, clean-build, compare the same workload and output, and
   reject changes inside the documented measurement noise.

Don't apply generic advice such as "all multiplication is slow", "use the smallest C
type", "unsigned is always slower", "make every loop branchless", or "unroll every hot
loop". The PC-FX V810 has hardware 32-bit multiply/divide, a small icache, a paged RAM
model, and a compiler whose decisions must be inspected.

## 6. Reproducible evidence

Run the C corpus shipped with this module:

```sh
PCFX_Skills/pcfx-v810-c/tests/run_codegen_probe.sh     # clang (default); PCFX_PROBE_COMPILER=gcc for the legacy compiler
```

The script compiles `tests/codegen_probe.c` with the standard SDK C flags and checks
stable instruction-level expectations. The exact register allocation is not part of the
contract. Review `build/pcfx-v810-c-probe.s` for the generated output. (The checked-in
`tests/reference-output-gcc-4.9.4.s` is the old GCC's output, kept only for history.)

## Related

`pcfx-v810-performance` (cycle/memory model and measured catalogue) ·
`pcfx-v810-profiling` (measure hot functions) · `pcfx-fixed-point` (replace float) ·
`pcfx-freestanding-runtime` (audit helpers) · the NEC V810 manual at
`DOCUMENTATION/CPU/v810-cpu-doc.pdf` (instruction semantics and documented timing).
