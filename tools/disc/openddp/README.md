# openddp

Open-source DDP 2.00 fileset creator in C (MIT). Reads a CDRWin cue sheet
and writes `DDPID`, `DDPMS`, `PQDESCR`, `IMAGE*.DAT`, optional `CDTEXT.BIN`
and `IMAGE.CUE`, and `CHECKSUM.MD5`. The command line follows `cue2ddp`.

    make && make test
    openddp -t album.cue DDP_OUT        # audio CD with CD-Text
    openddp album.cue                   # only check the cue sheet
    openddp --info --verify DDP_OUT     # inspect + verify MD5 and data-sector EDC

## Supported
- Audio: WAVE / BINARY (LE) / MOTOROLA (BE), 44.1 kHz 16-bit stereo; INDEX 00-99,
  PREGAP/POSTGAP, ISRC, CATALOG (EAN-13 / UPC-A, check digit validated),
  FLAGS PRE/DCP/4CH/SCMS. Missing first pre-gap is added as 2 s of silence.
- CD-Text from TITLE/PERFORMER/SONGWRITER/COMPOSER/ARRANGER/MESSAGE, or a
  binary file via CDTEXTFILE (CRC checked).
- Data tracks: MODE1/2048, MODE1/2352, MODE2/2048 (ISO -> XA Mode 2 Form 1),
  MODE2/2336, MODE2/2352. Mode 1 streams are stored as user data only
  (CDM `10`, SSM `0`, 2048 bytes/sector), as Sonoris DDP Creator does; the
  plant's encoder adds sync, header, EDC and ECC. Mode 2 streams are stored
  complete (SSM `7`, 2352 bytes/sector) with CDM `21` (Form 1 only), `22`
  (Form 2 only) or `2X` (both), read from each sector's sub-header; raw
  sectors are re-addressed if needed.
- An audio track that follows a data track without a 2 s pre-gap gets one
  (silence, INDEX 00), since players find audio tracks through the TOC.
- **Enhanced CD (CD-Extra)**: `REM SESSION 02` before the data FILE. Layout per
  Blue Book: 6750-sector first lead-out, 4500-sector lead-in, 150 pre-gap.
  openddp prints the track's LBA and warns if the ISO was not mastered for it
  (`mkisofs -C 0,<LBA>`). Mixed mode (data track 1) also works.
- Data tracks at the end of a session/before audio get an explicit 150-sector
  post-gap written into the image (`--no-postgap` to disable), so a plant
  cannot overwrite the last 150 data sectors assuming they are gap.

## Game discs (PC-FX and other fixed-LBA layouts)
Console games often read their data by absolute sector number, so the data
tracks must stay exactly where the build put them, even when that breaks
Yellow Book rules. openddp never moves data sectors: a data mode change
without the 150-sector pre-gap is a warning, and `--allow-short-tracks`
turns "track shorter than 4 s" from an error into a warning.

    openddp --allow-short-tracks -c -m "FE PCFX" fe.cue OUT_DIR
    openddp -i -y OUT_DIR

For the FE PC-FX build this gives four streams: Mode 1 track 1 (LBA 0),
Form 2 track 2 (LBA 1975, the raw sectors unchanged), Mode 1 track 3
(LBA 2089, plus a 150-sector post-gap) and the CD-DA tracks 4-15. Every
data byte is identical to the .bin files. Before pressing, ask the plant
whether its premastering accepts a 114-sector track and mode changes
without a pre-gap. If it does not, fix the layout in the game's disc build
(pad the Form 2 track to 300 sectors, add 150-sector pre-gaps and count
them in the archive's sector numbers), not in the DDP.

## Verification status
- Audio path: output is byte-identical to a reference DDP made by cue2ddp
  (`work/TestDDP`) for DDPMS, PQDESCR, CDTEXT.BIN and IMAGE.DAT, and passes
  `ddpinfo -y`. (DDPID differs only in cue2ddp's private vendor text field.)
- Data CDM/SSM: `10`/`0` for Mode 1 matches what the Sonoris DDP Creator
  binary writes. `21`/`22`/`2X` come from the DDP 2.00 code list (as ddplib
  reads it); SSM `7` for XA streams is not verified against a reference.
- Enhanced CD: field values are inferred, not verified against a reference
  Enhanced DDP: `NEW`='1' (offset 0x5B) on the
  first stream of a new session, a `00/00` PQ entry at each session's lead-in
  and an `AA` entry per session lead-out. Test an Enhanced DDP with your plant
  (or a Sonoris DDP Player / reference Enhanced DDP) before a production run.

## Player compatibility
- HOFA's premastering software (not necessarily the HOFA DDP Player) does not
  support CD-XA Mode 2 Form 1, as reported by Orc Face Games (CD.txt). This is
  their report; it has not been checked here. The FE PC-FX
  disc's only Mode 2 track (IMAGE02.DAT, CDM `22`) is Form 2, so this does not
  directly affect that disc. It does affect any `MODE2/2048` (Form 1) output.
