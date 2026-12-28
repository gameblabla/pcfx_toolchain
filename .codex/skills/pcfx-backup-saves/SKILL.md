---
name: pcfx-backup-saves
description: Create compliant NEC PC-FX BackupRAM (/SRAM) and FX-BMP (/CARD) save files via the BIOS filesystem dispatcher (libgamefx filesys.h). Enforces the mandatory per-game parent directory layout (never write files directly into the root directory), documents the modified PC-FX FAT directory entry format, gives a copy-pasteable save/load template, and explains how to verify .srm images. Use whenever implementing, porting, or debugging PC-FX save/load code.
---

# PC-FX BackupRAM & FX-BMP Saves

Use this whenever a PC-FX project reads or writes save data on internal BackupRAM
(`/SRAM`) or an external FX-BMP cartridge (`/CARD`).

## 1. Mandatory layout rule: one game directory in root, files inside it

**Never create save files directly in the root directory** (`/SRAM/GAME.SAV` or
`/CARD/GAME.SAV`).

Every retail PC-FX game creates a single parent directory in the root directory of
the backup volume and places all of its save file(s) inside that directory, with no
nested subdirectories:

```text
/SRAM/MYGAME/SAVE.DAT     ✅  correct (1 directory in root, file(s) inside)
/CARD/MYGAME/SAVE.DAT     ✅  correct (external FX-BMP)
/SRAM/MYGAME/SLOT1.DAT    ✅  correct (multiple files in the same game dir)

/SRAM/MYGAME.SAV          ❌  WRONG — loose file in root directory
/CARD/MYGAME.SAV          ❌  WRONG — loose file in root directory
/SRAM/MYGAME/SUB/SAVE.DAT ❌  WRONG — nested subdirectory (not used on PC-FX)
```

Why this matters:
- Retail PC-FX save layout and PC-FX backup extraction tools (such as David Shadoff's
  `PC-FX_Read_SAV_Format/getinfo.py`, tested across 24 retail games) assume **1 level
  of directory depth**: directories only in root, files only inside those directories.
- In `~/.pcfxemu/sram/` retail saves, every PC-FX title follows this layout:
  `Zeroigar` (`attr=0x10`) -> `Zeroigar`, `SAMEGAME_FX` -> `HISCORES`,
  `QueenOfQueens` -> `SAVEGAME`, `ANGELIQUE_SPECIAL.NHE` -> `SAVEDATA`,
  `TEAM_INNOCENT.HUD` -> `TI_1..TI_6`.
- Putting files directly in root is a known homebrew mistake. Do **not** copy the path
  layout of `examples/bios-save-game/src/main.c` (`/SRAM/STAR.SAV`) or
  `vendor/doompcfx/platform/pcfx_save.c` (`/SRAM/DOOMFX.SAV`); keep their BIOS init,
  persistent heap, and magic/checksum pattern, and add the parent directory.

## 2. Use the BIOS filesystem API (`<pcfx/filesys.h>`)

Link `libgamefx` and use `<pcfx/filesys.h>`. Do **not** touch BackupRAM hardware
directly or hand-edit FAT12 tables in app code: the BIOS owns formatting, directory
allocation, and commit-on-close across internal BackupRAM, FX-BMP, and PC-FXGA.

Key constants and calls (`vendor/libgamefx/include/pcfx/filesys.h`):

| Item | Value / behavior |
|---|---|
| `FILESYS_PATH_INTERNAL` | `"/SRAM"` (internal BackupRAM, 32 KiB) |
| `FILESYS_PATH_EXTERNAL` | `"/CARD"` (external FX-BMP / memory card) |
| `filesys_init(heap, size)` | Initializes the BIOS dispatcher (`0xFFF5A000`). `heap` is BIOS scratch space (not a full copy of BackupRAM), must be `>= 1024` bytes (use `static u8 fs_heap[8192];`), and must remain allocated while filesystem calls are made. |
| `filesys_mkdir(path)` | Creates the game directory. Treat `FILESYS_ERR_ALREADY_EXISTS` (`-32`) as success. |
| `filesys_save_file(path, src, len)` | Opens with `READ \| WRITE \| CREATE \| TRUNCATE`, writes `len` bytes, and commits on close. |
| `filesys_load_file(path, dst, cap, &got)` | Opens read-only, reads up to `cap` bytes, writes actual count to `got` when non-NULL. |
| `filesys_diskfree(path)` / `filesys_getblocks(path)` | Free bytes and allocation-unit size in bytes (negative/`-29` if missing or unformatted, `-19` if nothing mounted). Note BIOS v1.01 doubles both values for 128 sectors/cluster volumes (never created by BIOS format). |
| `filesys_remove(path)` | Removes a file. |
| `filesys_format(path)` | **Never** call automatically on an unrecognized/corrupt device — it wipes other games' saves. Only call from an explicit user-confirmed format prompt. |

Common error codes: `FILESYS_ERR_NOT_FOUND` (`-15`), `FILESYS_ERR_PATH_UNAVAILABLE`
(`-19`), `FILESYS_ERR_ALREADY_EXISTS` (`-32`), `FILESYS_ERR_DEVICE_UNAVAILABLE` (`-45`).
Use `filesys_strerror(rc)` for messages.

## 3. Copy-pasteable save/load template

```c
#include <pcfx/types.h>
#include <pcfx/filesys.h>

/* Replace MYGAME with a short, unique folder name for your game (ASCII/8.3 is
 * safest across tools and BIOS viewers; up to 18 bytes + optional .ext is
 * supported by the PC-FX extended FAT directory entry). */
#define SAVE_DIR_INT   FILESYS_PATH_INTERNAL "/MYGAME"
#define SAVE_FILE_INT  FILESYS_PATH_INTERNAL "/MYGAME/SAVE.DAT"
#define SAVE_DIR_EXT   FILESYS_PATH_EXTERNAL "/MYGAME"
#define SAVE_FILE_EXT  FILESYS_PATH_EXTERNAL "/MYGAME/SAVE.DAT"

/* Must stay allocated for as long as BIOS filesystem calls may be made. */
static u8 g_fs_heap[8192];
static int g_fs_ready = 0;

static const char *save_dir(int ext)  { return ext ? SAVE_DIR_EXT  : SAVE_DIR_INT;  }
static const char *save_file(int ext) { return ext ? SAVE_FILE_EXT : SAVE_FILE_INT; }

static int save_fs_ensure(void)
{
    if (g_fs_ready) return 1;
    if (filesys_init(g_fs_heap, (u32)sizeof(g_fs_heap)) < 0) return 0;
    g_fs_ready = 1;
    return 1;
}

static int save_write_device(int ext, const void *blob, u32 len)
{
    int rc;
    if (!save_fs_ensure()) return -1;
    /* Create the parent directory first; ignore it if it already exists. */
    rc = filesys_mkdir(save_dir(ext));
    if (rc < 0 && rc != FILESYS_ERR_ALREADY_EXISTS) return rc;
    return filesys_save_file(save_file(ext), blob, len);
}

static int save_read_device(int ext, void *blob, u32 cap, u32 *got_out)
{
    if (!save_fs_ensure()) return -1;
    return filesys_load_file(save_file(ext), blob, cap, got_out);
}
```

### Practical rules

- **Always include magic bytes, a version byte, and a checksum** in `blob`. Verify the
  exact byte length (or minimum required length), magic, version, and checksum on load.
  Watch for multi-char constant warnings (`-Wcharacter-constant-too-long`) when
  comparing magic bytes — compare one byte literal at a time (`buf[0] != 'W'`).
- **Cache existence checks.** Probing the BIOS filesystem every frame from a title or
  menu loop wastes CPU time and slows down emulation dramatically. Cache per-device
  existence (`-1` unchecked / `0` no / `1` yes) and update the cache on write.
- **Fallback behavior:** if you do not show a device picker (or when external FX-BMP is
  absent), try internal `/SRAM` first and fall back cleanly without dead-end prompts.
- **Do not keep `filesys_*` calls in hot gameplay loops** or while timing-sensitive
  audio/display work expects uninterrupted frame pacing.

### Moving a save from an older path

A build that once wrote `/SRAM/GAME.SAV` and now writes `/SRAM/MYGAME/GAME.SAV` must get all of these right
(worked example: `FE_game/pcfx/src/pfx_save.c`, `move_old` and `store_file`):

- **Look at the old file whenever the new one is not valid** (missing, empty, short, bad checksum), not only on
  `FILESYS_ERR_NOT_FOUND`. A failed write leaves an empty file, which would hide the old save for good. A new file
  with only settings in it must not hide games in the old one either.
- **The move needs room for a second copy and one more block for the directory.** `filesys_mkdir` can succeed and the
  write after it fail. Then remove what was left at the new path, and go on loading from *and saving to* the old file.
- **Remove a broken new file before writing.** Writing over a 0-byte entry that has no cluster reported success and
  lost the data (seen with the BIOS in `pcfx-headless`).
- **Read the new file back and compare before `filesys_remove(old)`.**
- Any "is there room / is there a save" check must count the old file too.
- Test with old-layout `.srm` files: plain, no free block, room for the file but not the directory, an empty new file.

## 4. PC-FX Backup Memory FAT format (for inspection & tools)

Full spec:
`https://github.com/pcfx-devel/PC-FX_Info/blob/main/FX-BMP/FX_Backup_Mem_Format.md`

- Volume OEM string at offset `0x03..0x0A`:
  - `"PCFXSram"` — internal BackupRAM (32 KiB)
  - `"PCFXCard"` — external FX-BMP cartridge (e.g. 32 KiB / 128 KiB / 1 MiB / 2 MiB)
- Modified 32-byte FAT directory entry (CP932 / Shift-JIS):
  - `0x00..0x07`: base filename bytes 0..7 (space-padded)
  - `0x08..0x0A`: extension bytes (3 bytes, space-padded)
  - `0x0B`: attribute (`0x10` = directory, `0x20` = file)
  - `0x0C..0x15`: extended base filename bytes 8..17 (10 bytes, zero-padded; gives up
    to 18 bytes before `.ext`)
  - `0x16..0x17`: time (u16 LE)
  - `0x18..0x19`: date (u16 LE)
  - `0x1A..0x1B`: first cluster (u16 LE)
  - `0x1C..0x1F`: file size (u32 LE)
- Emulator `.srm` files from `pcfx-headless` / Mednafen are 64 KiB:
  - Bytes `0x0000..0x7FFF`: internal BackupRAM (`PCFXSram`, 32 KiB)
  - Bytes `0x8000..0xFFFF`: external FX-BMP (`PCFXCard`, 32 KiB)

## 5. Verification

Never assume a save works just because the write call returned `0`. Verify both the
round-trip (write -> cold reboot -> load) and the on-volume directory layout.

1. Run with an isolated `--save-dir` so you do not overwrite the user's saves:
   ```bash
   "$PCFXEMU" --bios-dir "$PCFX_BIOS_DIR" --pcfx --save-dir /tmp/pcfx_save_test \
       --frames 2400 --commands save_cmds.txt game.cue
   ```
2. Split the 64 KiB `.srm` into its two 32 KiB volumes and inspect the directory layout
   (example check with Python, matching `PC-FX_Read_SAV_Format/getinfo.py`):
   ```bash
   python3 -c '
   import struct, sys
   data = open(sys.argv[1], "rb").read()
   for name, off in [("INTERNAL", 0x0000), ("EXTERNAL", 0x8000)]:
       vol = data[off:off+0x8000]
       bps, spc, rsv, nfats, rootent, tot, media, spfat = struct.unpack_from("<HBHBHHBH", vol, 0x0B)
       root_off = (rsv + nfats * spfat) * bps
       data_off = root_off + ((rootent * 32 + bps - 1) // bps) * bps
       print(name, vol[3:11])
       for i in range(rootent):
           e = vol[root_off + i*32 : root_off + (i+1)*32]
           if e[0] == 0: break
           if e[0] == 0xE5: continue
           base = (e[:8] + e[12:22]).rstrip(b"\x00 ").decode("cp932", "replace")
           ext  = e[8:11].rstrip(b"\x00 ").decode("cp932", "replace")
           attr = e[11]
           cl, sz = struct.unpack_from("<HI", e, 26)
           tag = "<DIR>" if attr == 0x10 else "<FILE - BAD IN ROOT>"
           full = f"{base}.{ext}" if ext else base
           print(f"  {full:19} {tag} clust={cl} size={sz}")
           if attr == 0x10:
               sub_off = data_off + (cl - 2) * bps * spc
               for j in range((bps * spc) // 32):
                   se = vol[sub_off + j*32 : sub_off + (j+1)*32]
                   if se[0] == 0: break
                   if se[0] == 0xE5: continue
                   sb = (se[:8] + se[12:22]).rstrip(b"\x00 ").decode("cp932", "replace")
                   sx = se[8:11].rstrip(b"\x00 ").decode("cp932", "replace")
                   scl, ssz = struct.unpack_from("<HI", se, 26)
                   if sb in (".", ".."): continue
                   sfull = f"{sb}.{sx}" if sx else sb
                   print(f"    {sfull:19} size={ssz} clust={scl}")
   ' /tmp/pcfx_save_test/sram/game.cue.srm
   ```
   Confirm every root entry is `<DIR>` and your save file(s) appear underneath it with
   the expected byte size. You can also split out a 32 KiB volume and run
   `python3 getinfo.py internal.sav` from `PC-FX_Read_SAV_Format` to confirm it extracts
   cleanly.
3. Cold-boot again (no `--state-in`) with the same `--save-dir` and verify the game
   detects and loads the saved data.

Notes on tool/emulator limits:
- `getinfo.py` expects a single volume (not a concatenated 64 KiB `.srm`) and is tested
  on 128 KiB FAT12 images; FAT16 is untested and 2 MiB images use 2-sector clusters.
- A clean emulator save/load proves the path layout and serialization, not retail
  FX-BMP timing or PC-FXGA BIOS differences; flag those if unverified on hardware.

## Related

- `pcfx-project-planning` · `pcfx-emulator-testing` · `pcfx-bringup`
