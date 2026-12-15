# PC-FX homebrew toolkit

This is a self-contained working bundle for making NEC PC-FX/V810 homebrew: compiler
source, `libgamefx` (and `libpcfx` for Doom), CD tools, a headless emulator, a large-game asset pipeline, working
examples, and the local PC-FX skill bundle for AI-assisted development.

The C compiler is V810 LLVM ([v810-llvm-pcfx](https://github.com/gameblabla/v810-llvm-pcfx),
cloned and built by `scripts/build-toolchain.sh --build`; see [Toolchain](#toolchain)).
The other source dependencies are pinned as submodules:

| Component | Location | Role |
|---|---|---|
| V810 GCC | `vendor/v810-gcc` | GCC 4.9.4/newlib build scripts, used for the newlib/libgcc sysroot |
| libgamefx | `vendor/libgamefx` | runtime, linker script, hardware APIs used by the examples (libpcfx fork with fixes) |
| libpcfx | `vendor/libpcfx` | original SDK and examples; used by Doom PC-FX only |
| pcfxtools | `vendor/pcfxtools` | original `bincat`, `pcfx-cdlink`, `huobj`, `hulib` |
| pcfxemu | `vendor/pcfxemu` | `v2` headless emulator and PC-FXGA support |
| Doom PC-FX | `vendor/doompcfx` | ambitious game/reference implementation |

## Quick start

```sh
git submodule update --init --recursive
./scripts/doctor.sh
./scripts/build-host-tools.sh
./scripts/build-toolchain.sh --build   # or --link/--copy an existing V810 LLVM install
./scripts/build-sdk.sh
./scripts/build-headless.sh

make -C examples/hello cd
PCFX_BIOS_DIR="$PWD/bios" \
  ./scripts/run-headless.sh --pcfx --frames 1800 \
  --screenshot build/hello.png examples/hello/game.cue
```

### BIOS and emulator locations

The toolkit does not include a PC-FX BIOS. Put your legally obtained standard BIOS at
`bios/pcfx.rom` relative to the toolkit root. `bios/` is ignored locally and is never
committed or packaged. Then point the emulator at that directory:

```sh
mkdir -p bios
# Copy your legally obtained dump to: bios/pcfx.rom
export PCFX_BIOS_DIR="$PWD/bios"
```

`pcfx-headless` accepts either this BIOS directory or the BIOS file itself through
`--bios-dir`. If no directory is supplied, the emulator also searches its normal
`$HOME/.pcfxemu` and `$HOME/.pcfxemu/bios` locations. The PC-FXGA BIOS may be placed in
the same directory under an accepted PC-FXGA name when using `--pcfxga`.

The expected bundled emulator path is
`$PCFX_TOOLKIT_ROOT/toolchain/bin/pcfx-headless`; run `./scripts/build-headless.sh` to
create it. `scripts/run-headless.sh` uses that bundled binary automatically, or you can
override it with `PCFX_HEADLESS=/path/to/pcfx-headless`. A source-tree build may also
exist at `vendor/pcfxemu/pcfx-headless`, but the `toolchain/bin` path is the release
and script default.

The scripts never download a BIOS, and the ignored local `bios/` directory is never
committed or packaged.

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


The copied `PCFX_Skills/` folder is the AI-facing reference. Start with
`PCFX_Skills/SKILLS.md`, then open the named `SKILL.md` in full. For a local `pi`
server, use `PCFX_LLM_ENDPOINT=http://127.0.0.1:8080 PCFX_SKILL_MODE=router PCFX_Skills/pi_pcfx.sh "..."`
(the wrapper accepts the existing `PCFX_LLM_*`
variables; `0.0.0.0` is a bind address, so `127.0.0.1` is normally the client URL).

The same skills are also exposed in the standard agent layouts:

- `.agents/skills/<skill-id>/` for repository-local Codex discovery.
- `.opencode/skills/<skill-id>/` for project-local OpenCode discovery.

Both agent layouts are checked-in materialized mirrors with the supporting scripts,
templates, and references beside each `SKILL.md`; `.opencode/opencode.json` registers
the OpenCode project skill directory. Treat `PCFX_Skills/` as the source of truth when
changing a skill, then refresh both mirrors with
`./scripts/sync-agent-skills.sh`. `PCFX_Skills/SKILLS.md` remains the router for `pi`
and other agents that use the bundle directly.

If `pi` is unavailable, generate a prompt with:

```sh
python3 PCFX_Skills/eval/build_prompt.py --mode select \
  --skills pcfx-bringup,pcfx-emulator-testing --out build/pcfx-system.md
```

## Large games

The original `bincat` is useful for small examples but is not the default large-asset
path. It reads whole files into memory and has 32-bit bookkeeping. The local Doom
workspace supplied an enhanced `pcfx-cdlink` with streamed `append`/`asset` files,
generated LBA headers, and optional CD-DA track handling. That source is preserved at
`tools/large-game/pcfxtools/` and is built as `toolchain/bin/pcfx-cdlink-large`.

The imported Doom scripts are under `tools/large-game/doom/`; the most generally useful
ones are `bake_wad.py`, `gen_pcfx_packs.py`, `gen_pcfx_cdassets.py`, `lz4_block.py`,
`pcfx_sum32.py`, and the V810/KING profiler readers. See
`examples/large-cd-assets/README.md` for a minimal streamed-data build.

## Movies (RAINBOW FMV)

`examples/rainbow-movie/` turns any mp4/mkv dropped into its `input/` folder into a bootable
disc that plays it: 256×480 interlaced RAINBOW video at 8 sectors a picture with KING ADPCM
stereo sound (`tools/rainbow/rainbow_movie.py` encodes it, `king_adpcm_enc.c` codes the
sound). The player library (`src/rainbow_player.h`) is one call, `Play_Video(lba)`, and finds
the movie through the drive's TOC before falling back to the linked LBA. `make validate`
gates it in the headless emulator.

## Mixed-mode discs

Build the host tools with `./scripts/build-host-tools.sh`. Disc generation uses Python 3 with NumPy.

Use `scripts/pcfx-rules.mk` and run `make cd`. Track 1 is the bundled generic
eSpeak NG warning. Track 2 contains the boot program and all `APPEND` files in
one MODE1/2352 track. Music starts on track 3, with two short demo WAVs by default.
Keep the CUE and **every** referenced BIN together.

```sh
make cd MODE1=1                     # MODE1/2048 fallback for CD-R testing
make cd TRACK1_WAV=my-warning.wav   # replace the warning
make cd CDDA_DIR=music              # replace demo tracks with sorted WAVs
make cd CDDA_DIR=                   # omit music
make disc-check
```

Set `APPEND` before including the rules. Keep only the startup program in the BIOS
load. The generated `build/lbas.h` counts the actual warning and the embedded
150-sector pre-gap. The rules relink until addresses settle. Both formats carry
2048 user bytes per sector and use identical logical addresses. Never hard-code
the first data LBA. Use the TOC and the linked offset for relocated discs.

## Discs for pressing

`tools/disc/pcfx_master.py` (any project: `make disc-check`, `make master`, `make ddp`) lays a
`pcfx-cdlink` disc out the way a pressing plant takes it: 2 s pre-gaps on mode changes, a 2 s
post-gap of empty sectors after the data, 4 s minimum tracks, raw MODE1/2352 sectors, then a
DDP 2.00 fileset through the bundled openddp. Rules and evidence: `tools/disc/README.md`.

## PC-FXGA / HuEXE

`tools/hu_exe.py` converts V810 ELF `PT_LOAD` segments into the `HuEXE001` executable
container understood by the imported `pcfxemu` branch. `examples/hello-huexe/` shows
the build. Run it with `--pcfxga` and a compatible BIOS. This avoids the standard
PC-FX disc boot path; it does not magically provide a missing BIOS to the emulator.

## Release bundle

Build the host tools, SDK, and emulator, then create a source-plus-binaries archive:

```sh
./scripts/build-host-tools.sh
./scripts/build-toolchain.sh
./scripts/build-sdk.sh
./scripts/build-headless.sh
./scripts/package-release.sh
./scripts/verify-release.sh dist/*.tar.gz
```

The tarball contains the initialized source submodules, copied skills, examples,
Python scripts, host binaries, `pcfx-headless`, and (when a toolchain is available)
the V810 LLVM toolchain under `toolchain/v810-llvm` (only the files PC-FX builds use,
even when the local `toolchain/v810-llvm` is a symlink to a full LLVM install) plus
`toolchain/v810-sysroot`. It excludes Git metadata,
build scratch files, and BIOSes.

## References

- [v810-llvm-pcfx](https://github.com/gameblabla/v810-llvm-pcfx)
- [v810-gcc](https://github.com/jbrandwood/v810-gcc)
- [pcfxtools](https://github.com/jbrandwood/pcfxtools)
- [libgamefx](https://github.com/gameblabla/libgamefx)
- [libpcfx](https://github.com/gameblabla/libpcfx)
- [doompcfx](https://github.com/gameblabla/doompcfx)
- [pcfxemu](https://github.com/gameblabla/pcfxemu/tree/v2)
