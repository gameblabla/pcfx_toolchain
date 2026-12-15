/* main.c - openddp: create DDP 2.00 filesets (audio CD and Enhanced CD)
 * from CDRWin cue sheets.
 * SPDX-License-Identifier: MIT
 */
#include "openddp.h"
#include "cdtext.h"
#include "ecc.h"
#include "md5.h"
#include <errno.h>
#include <getopt.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define MAX_STREAMS 32

typedef struct {
    char name[18];
    int session;
    const char *cdm;
    int ssm;                  /* 0: user data only (2048), 7: complete 2352 */
    int32_t start, length;    /* absolute sector, sectors */
    int first_track, last_track; /* indices into tracks[] */
    int32_t pre2, pst;
} stream;

static struct {
    int add_cue, add_cdtext, auto_postgap, checksums, relocate, allow_short;
    const char *master_id;
} opt = { 0, 0, 1, 1, 1, 0, NULL };

static int verbose = 1;

static void die(const char *fmt, ...)
{
    va_list ap;
    fputs("openddp: ", stderr);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

/* ---- fixed-width field helpers --------------------------------------- */

static void fld(uint8_t *rec, int off, int len, const char *s)
{
    int n = s ? (int)strlen(s) : 0;
    memset(rec + off, ' ', (size_t)len);
    if (n > len) n = len;
    if (n) memcpy(rec + off, s, (size_t)n);
}

static void fldn(uint8_t *rec, int off, int len, long v)
{
    char b[32];
    snprintf(b, sizeof b, "%0*ld", len, v);
    fld(rec, off, len, b);
}

/* ---- output files ---------------------------------------------------- */

static char outdir[4096];

static FILE *create(const char *name)
{
    char p[4200];
    FILE *fp;
    snprintf(p, sizeof p, "%s/%s", outdir, name);
    if (!(fp = fopen(p, "wb"))) die("cannot create '%s': %s", p, strerror(errno));
    return fp;
}

static void put(FILE *fp, const void *b, size_t n, const char *name)
{
    if (fwrite(b, 1, n, fp) != n) die("write error on %s: %s", name, strerror(errno));
}

static void finish(FILE *fp, const char *name)
{
    if (fclose(fp)) die("write error on %s: %s", name, strerror(errno));
}

/* ---- CDM codes ------------------------------------------------------- */

/* DDP 2.00 CD mode (CDM) codes, as Sonoris DDP Creator writes them ("DA",
 * "10" for Mode 1) and as ddplib reads them ("21"/"22" Mode 2 Form 1/2,
 * "2X" CD-ROM XA with both forms). */
static int is_mode1(enum track_mode m) { return m == TM_MODE1_2048 || m == TM_MODE1_2352; }

/* Which XA forms a Mode 2 track holds: bit 0 Form 1, bit 1 Form 2. */
static int xa_forms(const cue_sheet *cs, const cue_track *t)
{
    const cue_file *f = &cs->files[t->file];
    int ss = sector_size(t->mode), forms = 0, hdr;
    uint8_t b[2352];
    FILE *fp;
    int32_t n;
    if (t->mode == TM_MODE2_2048) forms = 1;
    if (t->lead_pad + t->pregap_gen + t->postgap_gen) forms |= 2;   /* gap sectors are Form 2 */
    if (t->mode != TM_MODE2_2336 && t->mode != TM_MODE2_2352) return forms;
    hdr = t->mode == TM_MODE2_2352 ? 16 : 0;
    if (!(fp = fopen(f->path, "rb"))) return forms | 3;
    if (fseeko(fp, (off_t)(f->data_offset + t->file_byte_start), SEEK_SET)) { fclose(fp); return forms | 3; }
    for (n = 0; n < t->file_frames && fread(b, 1, (size_t)ss, fp) == (size_t)ss; n++)
        forms |= (b[hdr + 2] & XA_SM_FORM2) ? 2 : 1;
    fclose(fp);
    return forms ? forms : 1;
}

static const char *cdm_of(const cue_sheet *cs, const cue_track *t)
{
    if (t->mode == TM_AUDIO) return "DA";
    if (is_mode1(t->mode)) return "10";
    switch (xa_forms(cs, t)) {
    case 1: return "21";
    case 2: return "22";
    default: return "2X";
    }
}

/* ---- sector generation ---------------------------------------------- */

static void gap_sector(uint8_t *sec, enum track_mode m, int32_t abs)
{
    static const uint8_t sh_gap[4] = { 0, 0, XA_SM_FORM2, 0 };
    switch (m) {
    case TM_AUDIO: memset(sec, 0, 2352); break;
    case TM_MODE1_2048: case TM_MODE1_2352: cd_encode_mode1(sec, abs - 150, NULL); break;
    default: cd_encode_mode2_form2(sec, abs - 150, sh_gap, NULL); break;
    }
}

static int relocated_tracks;

static void data_sector(uint8_t *sec, const uint8_t *in, enum track_mode m,
                        int32_t abs, int last)
{
    uint8_t sh[4] = { 0, 0, XA_SM_DATA, 0 };
    switch (m) {
    case TM_MODE1_2048: cd_encode_mode1(sec, abs - 150, in); break;
    case TM_MODE2_2048:
        if (last) sh[2] |= XA_SM_EOR | XA_SM_EOF;
        cd_encode_mode2_form1(sec, abs - 150, sh, in);
        break;
    case TM_MODE2_2336: cd_encode_mode2_raw(sec, abs - 150, in); break;
    case TM_MODE1_2352: case TM_MODE2_2352:
        memcpy(sec, in, 2352);
        if (cd_header_lba(sec) != abs - 150) {
            if (!opt.relocate)
                die("sector at %d carries address %d (use without --no-relocate to fix)",
                    abs - 150, cd_header_lba(sec));
            relocated_tracks = 1;
            cd_sector_header(sec, abs - 150, sec[15]);
            cd_regenerate(sec);
        }
        break;
    default: break;
    }
}

/* SSM 0 keeps the 2048 user bytes of a Mode 1 sector; the plant's encoder
 * adds sync, header, EDC and ECC from the stream start address. */
static void put_data(FILE *out, const uint8_t *sec, const stream *st)
{
    if (st->ssm == 0) put(out, sec + 16, 2048, st->name);
    else put(out, sec, 2352, st->name);
}

/* Write all sectors of stream st into IMAGE file; returns sectors written. */
static int32_t write_stream(const cue_sheet *cs, const stream *st, md5_ctx *unused)
{
    FILE *out = create(st->name);
    uint8_t sec[2352], in[2352];
    int32_t abs = st->start;
    int i;
    (void)unused;

    for (i = st->first_track; i <= st->last_track; i++) {
        const cue_track *t = &cs->tracks[i];
        const cue_file *f = &cs->files[t->file];
        int ss = sector_size(t->mode);
        int32_t n, gap = t->lead_pad + t->pregap_gen;
        FILE *in_fp;

        if (abs != t->abs_start) die("internal: layout mismatch on track %d", t->number);
        for (n = 0; n < gap; n++, abs++) {
            gap_sector(sec, t->mode, abs);
            if (t->mode == TM_AUDIO) put(out, sec, 2352, st->name);
            else put_data(out, sec, st);
        }
        if (!(in_fp = fopen(f->path, "rb"))) die("cannot open '%s': %s", f->path, strerror(errno));
        if (fseeko(in_fp, (off_t)(f->data_offset + t->file_byte_start), SEEK_SET))
            die("seek error in '%s'", f->path);
        if (verbose > 1) fprintf(stderr, "  track %02d: %d sectors from %s\n", t->number, t->file_frames, f->path);
        for (n = 0; n < t->file_frames; n++, abs++) {
            int64_t pos = t->file_byte_start + (int64_t)n * ss;
            size_t want = (size_t)ss, got;
            if (pos + ss > f->data_size) want = (size_t)(f->data_size > pos ? f->data_size - pos : 0);
            memset(in, 0, sizeof in);
            got = want ? fread(in, 1, want, in_fp) : 0;
            if (got != want) die("read error in '%s'", f->path);
            if (t->mode == TM_AUDIO) {
                if (f->type == FT_MOTOROLA)
                    for (size_t b = 0; b < 2352; b += 2) { uint8_t x = in[b]; in[b] = in[b + 1]; in[b + 1] = x; }
                put(out, in, 2352, st->name);
            } else {
                data_sector(sec, in, t->mode, abs, n == t->file_frames - 1);
                put_data(out, sec, st);
            }
        }
        fclose(in_fp);
        for (n = 0; n < t->postgap_gen; n++, abs++) {
            gap_sector(sec, t->mode, abs);
            if (t->mode == TM_AUDIO) put(out, sec, 2352, st->name);
            else put_data(out, sec, st);
        }
    }
    finish(out, st->name);
    return abs - st->start;
}

/* ---- ISO 9660 sanity check for data sessions ------------------------- */

static void check_iso(const cue_sheet *cs, const cue_track *t)
{
    const cue_file *f = &cs->files[t->file];
    uint8_t buf[2352];
    int ss = sector_size(t->mode), hdr = 0;
    FILE *fp;
    uint32_t root, vsize;
    int32_t lba1 = t->abs_idx[1] - 150;

    if (t->mode == TM_MODE1_2352) hdr = 16;
    else if (t->mode == TM_MODE2_2352) hdr = 24;
    else if (t->mode == TM_MODE2_2336) hdr = 8;
    if (!(fp = fopen(f->path, "rb"))) return;
    /* the volume starts at INDEX 01; any INDEX 00 pre-gap in the file precedes it */
    int32_t first = (t->has[0] && t->abs_idx[0] >= t->abs_start + t->lead_pad + t->pregap_gen)
                    ? t->abs_idx[1] - t->abs_idx[0] : 0;
    if (fseeko(fp, (off_t)(f->data_offset + t->file_byte_start + (int64_t)(first + 16) * ss),
               SEEK_SET) || fread(buf, 1, (size_t)ss, fp) != (size_t)ss) {
        fclose(fp);
        return;
    }
    fclose(fp);
    if (buf[hdr] != 1 || memcmp(buf + hdr + 1, "CD001", 5)) {
        fprintf(stderr, "note: track %d has no ISO 9660 volume descriptor at sector 16\n", t->number);
        return;
    }
    vsize = buf[hdr + 80] | buf[hdr + 81] << 8 | buf[hdr + 82] << 16 | (uint32_t)buf[hdr + 83] << 24;
    root = buf[hdr + 158] | buf[hdr + 159] << 8 | buf[hdr + 160] << 16 | (uint32_t)buf[hdr + 161] << 24;
    if (lba1 > 0 && root < (uint32_t)lba1)
        fprintf(stderr,
                "WARNING: track %d: the ISO 9660 file system addresses sectors from 0\n"
                "  (root directory at LBA %u) but the track starts at LBA %d.\n"
                "  The data session will not be readable. Rebuild the image for this\n"
                "  position, e.g.:  mkisofs -C 0,%d ...  (or xorriso -as mkisofs -C 0,%d)\n",
                t->number, root, lba1, lba1, lba1);
    else if (verbose)
        fprintf(stderr, "ISO 9660 volume on track %d: %u blocks, root at LBA %u, track at LBA %d\n",
                t->number, vsize, root, lba1);
}

/* ---- DDP metadata ---------------------------------------------------- */

static int ctl_adr(const cue_track *t) { return ((t->flags & 0xF) << 4) | 1; }

static void pq_entry(FILE *fp, const char *trk, const char *idx, int32_t abs,
                     int ctl, const char *isrc, const char *upc, int *count)
{
    uint8_t r[64];
    char b[16];
    int m, s, f;
    msf(abs, &m, &s, &f);
    memset(r, ' ', sizeof r);
    fld(r, 0, 4, "VVVS");
    fld(r, 4, 2, trk);
    fld(r, 6, 2, idx);
    snprintf(b, sizeof b, "%02d%02d%02d", m, s, f);
    fld(r, 10, 6, b);                 /* HRS (8..9) left blank */
    snprintf(b, sizeof b, "%02X", ctl);
    fld(r, 16, 2, b);                 /* C1: control/ADR; C2 (18..19) blank */
    if (isrc && *isrc) fld(r, 20, 12, isrc);
    if (upc && *upc) fld(r, 32, 13, upc);
    put(fp, r, 64, "PQDESCR");
    (*count)++;
}

static int write_pq(const cue_sheet *cs)
{
    FILE *fp = create("PQDESCR");
    int i, k, n = 0;
    char trk[3], idx[3];
    for (i = 0; i < cs->ntracks; i++) {
        const cue_track *t = &cs->tracks[i];
        int first = 1;
        if (i == 0 || cs->tracks[i - 1].session != t->session)
            pq_entry(fp, "00", "00", t->session == 1 ? 0 : cs->leadin[t->session],
                     ctl_adr(t), NULL, t->session == 1 ? cs->catalog : NULL, &n);
        for (k = 0; k < t->nidx; k++) {
            if (!t->has[k]) continue;
            snprintf(trk, 3, "%02d", t->number);
            snprintf(idx, 3, "%02d", k);
            pq_entry(fp, trk, idx, t->abs_idx[k], ctl_adr(t), first ? t->isrc : NULL, NULL, &n);
            first = 0;
        }
        if (i + 1 == cs->ntracks || cs->tracks[i + 1].session != t->session)
            pq_entry(fp, "AA", "01", cs->leadout[t->session], ctl_adr(t), NULL, NULL, &n);
    }
    /* final lead-out entry is repeated as end marker (as cue2ddp does) */
    pq_entry(fp, "AA", "01", cs->leadout[cs->nsessions],
             ctl_adr(&cs->tracks[cs->ntracks - 1]), NULL, NULL, &n);
    finish(fp, "PQDESCR");
    return n * 64;
}

static void ms_packet(FILE *fp, const char *dst, long dsl, long dss, const char *sub,
                      const char *cdm, const char *ssm_scr, long pre2, long pst,
                      const char *trk, const char *dsi, int newses)
{
    uint8_t r[128];
    memset(r, ' ', sizeof r);
    fld(r, 0x00, 4, "VVVM");
    fld(r, 0x04, 2, dst);
    fldn(r, 0x0E, 8, dsl);
    if (dss >= 0) fldn(r, 0x16, 8, dss);
    fld(r, 0x1E, 8, sub);
    fld(r, 0x26, 2, cdm);
    fld(r, 0x28, 2, ssm_scr);         /* SSM, SCR */
    if (pre2 >= 0) fldn(r, 0x2E, 4, pre2);
    if (pst > 0) fldn(r, 0x32, 4, pst);
    fld(r, 0x37, 2, trk);
    fldn(r, 0x47, 3, 17);             /* SIZ: length of DSI field */
    fld(r, 0x4A, 17, dsi);
    if (newses) fld(r, 0x5B, 1, "1"); /* NEW: stream starts a new session */
    put(fp, r, 128, "DDPMS");
}

static void write_ddpid(const cue_sheet *cs)
{
    FILE *fp = create("DDPID");
    uint8_t r[128];
    memset(r, ' ', sizeof r);
    fld(r, 0, 8, "DDP 2.00");
    fld(r, 8, 13, cs->catalog);
    /* MSS(21,8) MSL(29,8) MED(37,1) blank */
    fld(r, 38, 48, opt.master_id);
    /* BK(86) */
    fld(r, 87, 2, "CD");
    /* NSIDE SIDE NLAYER LAYER(89..92) SIZ(93,2) TXT(95,33) blank */
    put(fp, r, 128, "DDPID");
    finish(fp, "DDPID");
}

/* ---- checksum file --------------------------------------------------- */

static void write_md5(char names[][18], int n)
{
    FILE *out = create("CHECKSUM.MD5");
    uint8_t buf[1 << 16], d[16];
    char hex[33], p[4200];
    int i;
    for (i = 0; i < n; i++) {
        md5_ctx c;
        size_t r;
        FILE *fp;
        snprintf(p, sizeof p, "%s/%s", outdir, names[i]);
        if (!(fp = fopen(p, "rb"))) die("cannot reopen %s", p);
        md5_init(&c);
        while ((r = fread(buf, 1, sizeof buf, fp)) > 0) md5_update(&c, buf, r);
        fclose(fp);
        md5_final(&c, d);
        md5_hex(d, hex);
        fprintf(out, "%s *%s\n", hex, names[i]);
    }
    finish(out, "CHECKSUM.MD5");
}

static void write_cue(const cue_sheet *cs, const stream *st, int nst, int have_cdt)
{
    FILE *fp = create("IMAGE.CUE");
    int i, j, k, m, s, f, ses = 0;
    if (cs->catalog[0]) fprintf(fp, "CATALOG %s\n", cs->catalog);
    if (have_cdt) fprintf(fp, "CDTEXTFILE \"CDTEXT.BIN\"\n");
    for (j = 0; j < nst; j++) {
        if (st[j].session != ses) {
            ses = st[j].session;
            if (cs->nsessions > 1) fprintf(fp, "REM SESSION %02d\n", ses);
        }
        fprintf(fp, "FILE \"%s\" BINARY\n", st[j].name);
        for (i = st[j].first_track; i <= st[j].last_track; i++) {
            const cue_track *t = &cs->tracks[i];
            fprintf(fp, "  TRACK %02d %s\n", t->number,
                    t->mode == TM_AUDIO ? "AUDIO" :
                    st[j].ssm == 0 ? "MODE1/2048" : "MODE2/2352");
            if (t->flags & 0xB)
                fprintf(fp, "    FLAGS%s%s%s\n", (t->flags & 1) ? " PRE" : "",
                        (t->flags & 2) ? " DCP" : "", (t->flags & 8) ? " 4CH" : "");
            if (t->isrc[0]) fprintf(fp, "    ISRC %s\n", t->isrc);
            for (k = 0; k < t->nidx; k++) {
                if (!t->has[k]) continue;
                msf(t->abs_idx[k] - st[j].start, &m, &s, &f);
                fprintf(fp, "    INDEX %02d %02d:%02d:%02d\n", k, m, s, f);
            }
        }
    }
    finish(fp, "IMAGE.CUE");
}

/* ---- main ------------------------------------------------------------ */

static void usage(FILE *o)
{
    fprintf(o,
"usage: openddp [options] cuesheet [ddpdirectory]\n"
"       openddp --info [--verify] ddpdirectory\n"
"\n"
"Create a DDP 2.00 fileset (Red Book audio CD, mixed mode or Enhanced CD /\n"
"CD-Extra) from a CDRWin cue sheet. Without ddpdirectory only the cue sheet\n"
"is checked and a summary printed.\n"
"\n"
"  -t, --add-cdtext      write CD-Text (TITLE/PERFORMER/SONGWRITER/... or CDTEXTFILE)\n"
"  -c, --add-cuesheet    also write IMAGE.CUE describing the DDP image files\n"
"  -m, --master-id=ID    master identifier (max 48 characters)\n"
"      --no-checksum     do not write CHECKSUM.MD5\n"
"      --no-postgap      do not add an automatic 2 s post-gap after data tracks\n"
"      --no-relocate     fail instead of re-addressing raw data sectors\n"
"      --allow-short-tracks  accept tracks under 4 s (warning, not error), for\n"
"                        game discs whose data sits at fixed sector numbers\n"
"  -i, --info            show the content of an existing DDP fileset\n"
"  -y, --verify          with --info: verify checksum files\n"
"  -q, --quiet / -v, --verbose\n"
"      --help, --version\n"
"\n"
"Enhanced CD: put the data track in a second session with 'REM SESSION 02'\n"
"in the cue sheet, e.g. TRACK nn MODE2/2048 for a plain .iso file.\n");
}

int main(int argc, char **argv)
{
    static const struct option lo[] = {
        { "add-cdtext", 0, 0, 't' }, { "add-cuesheet", 0, 0, 'c' },
        { "master-id", 1, 0, 'm' }, { "no-checksum", 0, 0, 1 },
        { "no-postgap", 0, 0, 2 }, { "no-relocate", 0, 0, 3 },
        { "allow-short-tracks", 0, 0, 4 },
        { "info", 0, 0, 'i' }, { "verify", 0, 0, 'y' },
        { "quiet", 0, 0, 'q' }, { "verbose", 0, 0, 'v' },
        { "help", 0, 0, 'h' }, { "version", 0, 0, 'V' }, { 0, 0, 0, 0 }
    };
    cue_sheet *cs;
    stream st[MAX_STREAMS];
    char names[MAX_STREAMS + 4][18];
    int nst = 0, nnames = 0, c, info = 0, verify = 0, i;
    uint8_t *cdt = NULL;
    size_t cdtlen = 0;
    FILE *ms;

    while ((c = getopt_long(argc, argv, "tcm:iyqvhV", lo, NULL)) != -1) {
        switch (c) {
        case 't': opt.add_cdtext = 1; break;
        case 'c': opt.add_cue = 1; break;
        case 'm':
            if (strlen(optarg) > 48) die("master id longer than 48 characters");
            opt.master_id = optarg; break;
        case 1: opt.checksums = 0; break;
        case 2: opt.auto_postgap = 0; break;
        case 3: opt.relocate = 0; break;
        case 4: opt.allow_short = 1; break;
        case 'i': info = 1; break;
        case 'y': verify = 1; break;
        case 'q': verbose = 0; break;
        case 'v': verbose++; break;
        case 'h': usage(stdout); return 0;
        case 'V': printf("openddp %s\n", OPENDDP_VERSION); return 0;
        default: usage(stderr); return 2;
        }
    }
    if (info) {
        if (optind + 1 != argc) { usage(stderr); return 2; }
        return ddp_info(argv[optind], verify);
    }
    if (optind >= argc || argc - optind > 2) { usage(stderr); return 2; }

    cs = calloc(1, sizeof *cs);
    if (!cs) die("out of memory");
    if (cue_parse(argv[optind], cs) || cue_layout(cs, opt.auto_postgap, opt.allow_short))
        die("cue sheet has errors, no DDP written");
    if (verbose) cue_summary(cs, stdout);

    /* CD-Text */
    if (opt.add_cdtext) {
        if (cs->cdtextfile[0]) {
            FILE *fp = fopen(cs->cdtextfile, "rb");
            long n;
            if (!fp) die("cannot open CD-Text file '%s'", cs->cdtextfile);
            fseek(fp, 0, SEEK_END); n = ftell(fp); rewind(fp);
            /* optional 4-byte MMC header (size word) */
            cdt = malloc((size_t)n);
            if (!cdt || fread(cdt, 1, (size_t)n, fp) != (size_t)n) die("cannot read '%s'", cs->cdtextfile);
            fclose(fp);
            cdtlen = (size_t)n;
            if (cdtlen % 18 == 4) { memmove(cdt, cdt + 4, cdtlen - 4); cdtlen -= 4; }
            if (cdtlen < 18 || (cdtlen % 18 != 0 && cdtlen % 18 != 1) || (cdt[0] & 0x80) == 0)
                die("'%s' does not look like a binary CD-Text file", cs->cdtextfile);
            for (size_t p = 0; p + 18 <= cdtlen; p += 18)
                if (cdtext_crc(cdt + p, 16) != (uint16_t)(cdt[p + 16] << 8 | cdt[p + 17]))
                    fprintf(stderr, "warning: CD-Text pack %zu has a bad CRC\n", p / 18);
        } else {
            cdtext_info ci;
            memset(&ci, 0, sizeof ci);
            ci.first_track = cs->tracks[0].number;
            ci.last_track = cs->tracks[cs->ntracks - 1].number;
            for (int fld_ = 0; fld_ < CDT_FIELDS; fld_++) {
                ci.text[fld_][0] = cs->cdt[fld_];
                for (i = 0; i < cs->ntracks; i++)
                    ci.text[fld_][cs->tracks[i].number] = cs->tracks[i].cdt[fld_];
            }
            cdt = cdtext_encode(&ci, &cdtlen);
            if (!cdt) fprintf(stderr, "warning: --add-cdtext given but no CD-Text found (or too much text)\n");
        }
    }

    /* data streams: one per session and CD mode */
    for (i = 0; i < cs->ntracks; i++) {
        const cue_track *t = &cs->tracks[i];
        const char *cdm = cdm_of(cs, t);
        if (nst && st[nst - 1].session == t->session && !strcmp(st[nst - 1].cdm, cdm) &&
            st[nst - 1].start + st[nst - 1].length == t->abs_start) {
            st[nst - 1].last_track = i;
            st[nst - 1].length = t->abs_end - st[nst - 1].start;
            continue;
        }
        if (nst == MAX_STREAMS) die("too many data streams");
        memset(&st[nst], 0, sizeof st[nst]);
        if (nst == 0) strcpy(st[nst].name, "IMAGE.DAT");
        else snprintf(st[nst].name, sizeof st[nst].name, "IMAGE%02d.DAT", nst + 1);
        st[nst].session = t->session;
        st[nst].cdm = cdm;
        st[nst].ssm = is_mode1(t->mode) ? 0 : 7;
        st[nst].start = t->abs_start;
        st[nst].length = t->abs_end - t->abs_start;
        st[nst].first_track = st[nst].last_track = i;
        /* pre-gap of the stream's first track, held in the stream */
        st[nst].pre2 = t->has[0] ? t->abs_idx[1] - t->abs_idx[0] : -1;
        nst++;
    }
    for (i = 0; i < nst; i++)
        st[i].pst = cs->tracks[st[i].last_track].postgap_gen;

    if (optind + 1 == argc) {
        printf("cue sheet OK (no DDP directory given, nothing written)\n");
        return 0;
    }
    snprintf(outdir, sizeof outdir, "%s", argv[optind + 1]);

    for (i = 0; i < cs->ntracks; i++)
        if (is_data(cs->tracks[i].mode)) check_iso(cs, &cs->tracks[i]);

    for (i = 0; i < nst; i++) {
        if (verbose) printf("writing %s (%d sectors at LBA %d, CDM %s, %d bytes/sector, session %d)\n",
                            st[i].name, st[i].length, st[i].start - 150, st[i].cdm,
                            st[i].ssm ? 2352 : 2048, st[i].session);
        if (write_stream(cs, &st[i], NULL) != st[i].length) die("internal: stream length mismatch");
    }
    if (relocated_tracks)
        fprintf(stderr, "note: raw data sector addresses were rewritten for their disc position\n");

    write_ddpid(cs);
    strcpy(names[nnames++], "DDPID");
    strcpy(names[nnames++], "DDPMS");
    ms = create("DDPMS");
    if (cdt) {
        FILE *fp = create("CDTEXT.BIN");
        put(fp, cdt, cdtlen, "CDTEXT.BIN");
        finish(fp, "CDTEXT.BIN");
        ms_packet(ms, "S0", (long)cdtlen, -1, "CDTEXT", "", "", -1, 0, "00", "CDTEXT.BIN", 0);
    }
    {
        int pqlen = write_pq(cs);
        ms_packet(ms, "S0", pqlen, -1, "PQ DESCR", "", "", -1, 0, "", "PQDESCR", 0);
    }
    strcpy(names[nnames++], "PQDESCR");
    for (i = 0; i < nst; i++) {
        ms_packet(ms, "D0", st[i].length, st[i].start, "", st[i].cdm, st[i].ssm ? "70" : "00",
                  st[i].pre2, st[i].pst, "", st[i].name,
                  st[i].session > 1 && (i == 0 || st[i - 1].session != st[i].session));
        strcpy(names[nnames++], st[i].name);
    }
    finish(ms, "DDPMS");
    if (cdt) strcpy(names[nnames++], "CDTEXT.BIN");
    if (opt.add_cue) write_cue(cs, st, nst, cdt != NULL);
    if (opt.checksums) write_md5(names, nnames);
    if (verbose) printf("DDP written to %s\n", outdir);
    free(cdt);
    cue_free(cs);
    free(cs);
    return 0;
}
