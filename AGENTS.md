# PC-FX homebrew toolkit

This repository is a reproducible PC-FX/V810 development bundle. Read
`PCFX_Skills/AGENTS.md` and `PCFX_Skills/SKILLS.md` before making hardware claims or
changing a sample. The copied skills are the measured local reference for KING,
Tetsu, VDC, KRAM, timing, fixed-point math, V810 performance, CD assets, and
headless testing.

## Layout

- `vendor/v810-gcc/` — pinned GCC 4.9.4/binutils/newlib source; only used to build the
  newlib/libgcc sysroot (the compiler is V810 LLVM, see Toolchain below).
- `vendor/libgamefx/` — pinned PC-FX library the examples and new projects link
  (`-lgamefx`): a libpcfx fork with hardware fixes, same headers, plus the linker
  script and `crt0.o`. `scripts/build-sdk.sh` builds it into `vendor/libgamefx/build/`.
- `vendor/libpcfx/` — original PC-FX SDK and its examples; kept only for Doom PC-FX
  until it moves to libgamefx.
- `vendor/pcfxtools/` — original small host tools, retained for compatibility.
- `vendor/pcfxemu/` — pinned `v2` emulator source and headless build.
- `vendor/doompcfx/` — ambitious Doom PC-FX reference implementation.
- `PCFX_Skills/` — copied local AI skill bundle, including the `pi` wrapper and evals.
- `tools/large-game/doom/` — imported larger-game asset/profiling scripts from the
  local Doom workspace.
- `tools/large-game/pcfxtools/` — enhanced `pcfx-cdlink` source used for streamed
  `append` assets, LBA headers, and optional CD-DA tracks.
- `examples/` — small bring-up, HuEXE, large-CD-asset, and RAINBOW still/pan projects.
- `tools/rainbow/` — RAINBOW (HuC6271) still/video encoder, strict inspector, legacy
  repair, host tests, the still-image emulator gate, the movie encoder
  (`rainbow_movie.py`: mp4/mkv -> 256x480i + KING ADPCM stereo), the KING ADPCM encoder
  and the movie emulator gate (`PCFX_Skills/pcfx-rainbow`).
- `tools/disc/` — `pcfx_master.py`: Red/Yellow Book layout for pressing, checks, and DDP
  filesets through openddp (`make master` / `make ddp`; `PCFX_Skills/pcfx-cd-assets`).
- `tools/docs/` — `wri2pdf.py`: converts the Japanese Windows Write manuals to PDF or
  UTF-8 text (`--text`); the PDFs are in `DOCUMENTATION/ORIGINAL_JPN/PDF/`.
- `scripts/` — dependency checks, builds, emulator execution, and release packaging.

## Non-negotiable facts

- Do not invent PC-FX register semantics. Use the copied skills, `libgamefx`/`libpcfx`, the
  manuals in `DOCUMENTATION/`, and the emulator source.
- For hardware-facing questions and changes, resolve conflicts in this order:
  the original Japanese Hudson Soft manuals in `DOCUMENTATION/ORIGINAL_JPN/`,
  confirmed real-hardware tests recorded by the skills, `vendor/pcfxemu/` source,
  then SDK/examples, local project evidence, emulator output, and general
  knowledge. This order applies to new bring-up, bringing up an existing user
  project, debugging, refactoring, and optimization. The emulator source is
  authoritative for what the emulator implements, not proof of retail hardware
  behavior; record unresolved conflicts instead of silently choosing a lower-
  priority source.
- The V810 has a built-in single-precision FPU, but it is slow (several to tens of
  cycles per op) and `double` is soft-float, so it is not advisable in games:
  performance-critical code uses fixed-point arithmetic; `float` is fine only in cold code.
- Colours are legal by default: the converters only make words whose red, green and blue are in 0..255, for CRTs smear others.
  `make ILLEGAL_COLORS=1` (or `PCFX_ILLEGAL_COLORS=1`) allows them, with a warning; only for LCDs and upscalers, and only if the user asks.
- A clean emulator run is not proof of retail hardware correctness.
- Do not put a PC-FX or PC-FXGA BIOS in this repository or in a release tarball.
  Supply a legally obtained dump through `PCFX_BIOS_DIR` or `--bios-dir` locally.
- A HuEXE/PC-FXGA executable bypasses the normal bootable-CD path and is the useful
  fallback when a project cannot make a standard disc image. The current headless
  emulator still needs a compatible BIOS image to initialize its machine; it is not
  a BIOS-free emulator.
- Any skill added or updated in `PCFX_Skills/` must work across projects: avoid
  hardcoding project- or game-specific filenames, symbols, offsets, or conventions.
  Keep examples generic unless a pattern is broadly applicable across PC-FX projects,
  or belongs in a general-purpose offline tool (for example, converting PC-98 graphics
  or another popular file format).

## Normal workflow

```sh
git submodule update --init --recursive
./scripts/doctor.sh
./scripts/build-host-tools.sh
./scripts/build-toolchain.sh --build   # or --link/--copy an existing V810 LLVM install
./scripts/build-sdk.sh
./scripts/build-headless.sh
make -C examples/hello cd
PCFX_BIOS_DIR=/path/to/bios ./scripts/run-headless.sh \
    --pcfx --frames 1800 --screenshot build/hello.png examples/hello/game.cue
```

For a new project, use `scripts/new-project.sh NAME DEST` (`--template pc98-480i` for a
PC-98 port) and begin from the verified
bring-up template. For FMV, start from `examples/rainbow-movie` (drop a video in `input/`).
A disc meant for pressing is laid out by `make master` / `make ddp` (`tools/disc/README.md`),
and its program finds data through the drive's TOC first, linked LBAs only as a fallback. For a large game, keep only the boot program in the BIOS-loaded
region and put large data behind `append` in `cdlink.txt`; inspect the generated LBA
header before writing a loader.

## Toolchain

The compiler is the V810 LLVM from
[gameblabla/v810-llvm-pcfx](https://github.com/gameblabla/v810-llvm-pcfx): `clang`
with `--target=v810-unknown-pcfx` and `ld.lld`. The `pcfx` target keeps the v810-gcc
calling convention and leading-`_` symbol names, so it links against `libgamefx` (built
with clang by `scripts/build-sdk.sh`) and a small newlib/libgcc sysroot built by
v810-gcc. Project Makefiles include `scripts/pcfx-rules.mk` (the common build rules every
example uses; `make icache` trains an instruction-cache layout, see `tools/icache/README.md`; `make ktrace` / `make kwait`
replay a cycle trace for KING-write stalls and what-ifs, see `tools/v810sim/README.md`),
which includes `scripts/pcfx-toolchain.mk`, which defines `CC`,
`AS`, `LD`, `OBJCOPY`, `PCFX_CFLAGS`, `PCFX_LDFLAGS` and `PCFX_LIBS`
(`-mllvm -v810-sda-threshold=256` replaces GCC's `-msda=256`).

| Path | Contents |
|---|---|
| `toolchain/v810-llvm` | LLVM install (`bin/clang`, `bin/ld.lld`, `llvm-*`, `lib/clang`) |
| `toolchain/v810-sysroot` | newlib headers, `libc.a`/`libm.a`/`libsim.a`, `libgcc.a` |
| `toolchain/bin/` | `bincat`, `pcfx-cdlink`, `pcfx-headless`, other host tools |

The scripts look for the compiler in `V810_LLVM`, then `toolchain/v810-llvm`, then
`/opt/v810-llvm`; and for the sysroot in `V810_SYSROOT`, then `toolchain/v810-sysroot`.
`source scripts/env.sh` exports both. Set `PCFX_TOOLCHAIN_DIR` when `toolchain/` has
been moved. `scripts/build-toolchain.sh` installs them:

```sh
./scripts/build-toolchain.sh --build              # clone + build v810-llvm-pcfx (pinned)
./scripts/build-toolchain.sh --link /path/install # symlink an existing install (no copy)
./scripts/build-toolchain.sh --copy /path/install # copy only the files PC-FX builds use
# sysroot: copied from a v810-gcc install (V810_GCC, toolchain/v810-gcc, /opt/v810-gcc),
# or --sysroot-from PATH, or --sysroot-build (builds vendor/v810-gcc once)
```

GNU as and LLVM disagree on where a 16-bit immediate relocation points, so the
sysroot archives are rewritten for `ld.lld` by `tools/v810-gnu-relocs-for-lld.py`
during installation. Do not link those converted archives with GNU `v810-ld`, and do
not link other GNU-assembled objects with `ld.lld` without running that tool on them.
