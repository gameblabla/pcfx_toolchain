/* cue.c - CDRWin cue sheet parser and disc layout.
 * SPDX-License-Identifier: MIT
 */
#include "openddp.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static const char *cur_path;
static int cur_line;
static int nerrors;

static void perr(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s:%d: error: ", cur_path, cur_line);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
    nerrors++;
}

static void pwarn(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s:%d: warning: ", cur_path, cur_line);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}

int sector_size(enum track_mode m)
{
    switch (m) {
    case TM_MODE1_2048: case TM_MODE2_2048: return 2048;
    case TM_MODE2_2336: return 2336;
    default: return 2352;
    }
}

int is_data(enum track_mode m) { return m != TM_AUDIO; }

const char *mode_name(enum track_mode m)
{
    static const char *n[] = { "AUDIO", "MODE1/2048", "MODE1/2352",
                               "MODE2/2048", "MODE2/2336", "MODE2/2352" };
    return n[m];
}

void msf(int32_t f, int *m, int *s, int *fr)
{
    *m = (int)(f / 4500); *s = (int)((f / 75) % 60); *fr = (int)(f % 75);
}

/* --- tokenizer ---------------------------------------------------------- */

static char *skipws(char *p) { while (*p && isspace((unsigned char)*p)) p++; return p; }

/* Next word; quoted strings run to the LAST quote on the line (as cue2ddp). */
static char *word(char **pp, char *buf, size_t n)
{
    char *p = skipws(*pp), *e;
    size_t l;
    if (!*p) return NULL;
    if (*p == '"') {
        p++;
        e = strrchr(p, '"');
        if (!e) { e = p + strlen(p); while (e > p && isspace((unsigned char)e[-1])) e--; }
        l = (size_t)(e - p);
        *pp = *e ? e + 1 : e;
    } else {
        e = p;
        while (*e && !isspace((unsigned char)*e)) e++;
        l = (size_t)(e - p);
        *pp = e;
    }
    if (l >= n) l = n - 1;
    memcpy(buf, p, l);
    buf[l] = 0;
    return buf;
}

static int parse_time(const char *s, int32_t *out)
{
    int m, sec, f;
    char c;
    if (sscanf(s, "%d:%d:%d%c", &m, &sec, &f, &c) != 3 || m < 0 || sec < 0 ||
        sec > 59 || f < 0 || f > 74)
        return -1;
    *out = (int32_t)m * 4500 + sec * 75 + f;
    return 0;
}

static int ean_ok(const char *s)
{
    int i, sum = 0;
    if (strlen(s) != 13) return 0;
    for (i = 0; i < 13; i++) if (!isdigit((unsigned char)s[i])) return 0;
    for (i = 0; i < 12; i++) sum += (s[i] - '0') * ((i & 1) ? 3 : 1);
    return (10 - sum % 10) % 10 == s[12] - '0';
}

static int isrc_ok(const char *s)
{
    int i;
    if (strlen(s) != 12) return 0;
    for (i = 0; i < 5; i++) if (!isalnum((unsigned char)s[i])) return 0;
    for (i = 5; i < 12; i++) if (!isdigit((unsigned char)s[i])) return 0;
    return 1;
}

static void resolve(char *out, size_t n, const char *cuepath, const char *name)
{
    const char *sl;
    if (name[0] == '/' || !(sl = strrchr(cuepath, '/'))) {
        snprintf(out, n, "%s", name);
        return;
    }
    snprintf(out, n, "%.*s/%s", (int)(sl - cuepath), cuepath, name);
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static int open_wave(cue_file *f)
{
    FILE *fp = fopen(f->path, "rb");
    uint8_t h[12], ch[8], fmt[16];
    int have_fmt = 0;
    if (!fp) { perr("cannot open '%s': %s", f->path, strerror(errno)); return -1; }
    if (fread(h, 1, 12, fp) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        perr("'%s' is not a RIFF/WAVE file", f->path); fclose(fp); return -1;
    }
    while (fread(ch, 1, 8, fp) == 8) {
        uint32_t sz = le32(ch + 4);
        if (!memcmp(ch, "fmt ", 4)) {
            if (sz < 16 || fread(fmt, 1, 16, fp) != 16) break;
            if (fseek(fp, (long)(sz - 16 + (sz & 1)), SEEK_CUR)) break;
            have_fmt = 1;
            if (!((fmt[0] | fmt[1] << 8) == 1 || (fmt[0] | fmt[1] << 8) == 0xFFFE) ||
                (fmt[2] | fmt[3] << 8) != 2 || le32(fmt + 4) != 44100 ||
                (fmt[14] | fmt[15] << 8) != 16) {
                perr("'%s': audio must be PCM 44.1 kHz, 16 bit, stereo", f->path);
                fclose(fp); return -1;
            }
        } else if (!memcmp(ch, "data", 4)) {
            if (!have_fmt) break;
            f->data_offset = ftell(fp);
            f->data_size = sz;
            /* tolerate bogus/oversized data length (streamed WAVs) */
            if (fseek(fp, 0, SEEK_END) == 0) {
                int64_t end = ftell(fp);
                if (sz == 0xFFFFFFFFu || f->data_offset + f->data_size > end)
                    f->data_size = end - f->data_offset;
            }
            fclose(fp);
            return 0;
        } else if (fseek(fp, (long)(sz + (sz & 1)), SEEK_CUR)) break;
    }
    perr("'%s': no fmt/data chunk found", f->path);
    fclose(fp);
    return -1;
}

static int open_binary(cue_file *f)
{
    FILE *fp = fopen(f->path, "rb");
    if (!fp) { perr("cannot open '%s': %s", f->path, strerror(errno)); return -1; }
    fseek(fp, 0, SEEK_END);
    f->data_offset = 0;
    f->data_size = ftell(fp);
    fclose(fp);
    return 0;
}

static char **cdt_slot(cue_sheet *cs, cue_track *t, const char *kw)
{
    static const char *names[CDT_FIELDS] = { "TITLE", "PERFORMER", "SONGWRITER",
                                             "COMPOSER", "ARRANGER", "MESSAGE" };
    int i;
    for (i = 0; i < CDT_FIELDS; i++)
        if (!strcmp(kw, names[i])) return t ? &t->cdt[i] : &cs->cdt[i];
    return NULL;
}

int cue_parse(const char *path, cue_sheet *cs)
{
    FILE *fp;
    char line[8192], kw[64], arg[4096], arg2[64];
    cue_track *t = NULL;
    int session = 1, ntrack_in_session = 0;

    memset(cs, 0, sizeof *cs);
    nerrors = 0;
    cur_path = path;
    cur_line = 0;
    if (!strcmp(path, "-")) { fp = stdin; cur_path = "<stdin>"; }
    else if (!(fp = fopen(path, "r"))) {
        fprintf(stderr, "cannot open cue sheet '%s': %s\n", path, strerror(errno));
        return -1;
    }

    while (fgets(line, sizeof line, fp)) {
        char *p = line, **slot;
        size_t l = strlen(line);
        cur_line++;
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (cur_line == 1 && (uint8_t)p[0] == 0xEF && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF)
            p += 3;
        if (!word(&p, kw, sizeof kw)) continue;
        for (char *c = kw; *c; c++) *c = (char)toupper((unsigned char)*c);

        if (!strcmp(kw, "REM")) {
            /* REM SESSION nn (CDRWin / ImgBurn multi-session syntax) */
            if (word(&p, arg2, sizeof arg2) && !strcasecmp(arg2, "SESSION") &&
                word(&p, arg2, sizeof arg2)) {
                int s = atoi(arg2);
                if (s < 1 || s > MAX_SESSIONS || s < session || s > session + 1)
                    perr("invalid session number %s", arg2);
                else if (s != session) {
                    if (!ntrack_in_session) perr("session %d has no tracks", session);
                    session = s;
                    ntrack_in_session = 0;
                }
            }
        } else if (!strcmp(kw, "CATALOG")) {
            if (!word(&p, arg, sizeof arg)) { perr("CATALOG needs an argument"); continue; }
            if (strlen(arg) == 12) { memmove(arg + 1, arg, 13); arg[0] = '0'; }
            if (!ean_ok(arg)) perr("invalid UPC/EAN '%s' (bad length or check digit)", arg);
            else snprintf(cs->catalog, sizeof cs->catalog, "%s", arg);
        } else if (!strcmp(kw, "CDTEXTFILE")) {
            if (word(&p, arg, sizeof arg)) resolve(cs->cdtextfile, sizeof cs->cdtextfile, path, arg);
        } else if (!strcmp(kw, "FILE")) {
            cue_file *f;
            if (cs->nfiles >= MAX_FILES) { perr("too many files"); continue; }
            if (!word(&p, arg, sizeof arg)) { perr("FILE needs a file name"); continue; }
            f = &cs->files[cs->nfiles];
            resolve(f->path, sizeof f->path, path, arg);
            if (!word(&p, arg2, sizeof arg2)) strcpy(arg2, "BINARY");
            if (!strcasecmp(arg2, "WAVE")) f->type = FT_WAVE;
            else if (!strcasecmp(arg2, "BINARY")) f->type = FT_BINARY;
            else if (!strcasecmp(arg2, "MOTOROLA")) f->type = FT_MOTOROLA;
            else { perr("unsupported file type '%s'", arg2); continue; }
            if ((f->type == FT_WAVE ? open_wave(f) : open_binary(f)) == 0)
                cs->nfiles++;
            t = NULL;
        } else if (!strcmp(kw, "TRACK")) {
            int n;
            if (!cs->nfiles) { perr("TRACK before FILE"); continue; }
            if (cs->ntracks >= MAX_TRACKS) { perr("too many tracks"); continue; }
            if (!word(&p, arg2, sizeof arg2) || (n = atoi(arg2)) < 1 || n > 99) {
                perr("invalid track number"); continue;
            }
            if (cs->ntracks && n != cs->tracks[cs->ntracks - 1].number + 1)
                perr("track %d does not follow track %d", n, cs->tracks[cs->ntracks - 1].number);
            t = &cs->tracks[cs->ntracks++];
            memset(t, 0, sizeof *t);
            t->number = n;
            t->session = session;
            t->file = cs->nfiles - 1;
            ntrack_in_session++;
            if (!word(&p, arg2, sizeof arg2)) arg2[0] = 0;
            if (!strcasecmp(arg2, "AUDIO")) t->mode = TM_AUDIO;
            else if (!strcasecmp(arg2, "MODE1/2048")) t->mode = TM_MODE1_2048;
            else if (!strcasecmp(arg2, "MODE1/2352")) t->mode = TM_MODE1_2352;
            else if (!strcasecmp(arg2, "MODE2/2048")) t->mode = TM_MODE2_2048;
            else if (!strcasecmp(arg2, "MODE2/2336")) t->mode = TM_MODE2_2336;
            else if (!strcasecmp(arg2, "MODE2/2352")) t->mode = TM_MODE2_2352;
            else perr("unsupported track type '%s'", arg2);
            if (is_data(t->mode)) t->flags |= 4;
            if (is_data(t->mode) && cs->files[t->file].type == FT_WAVE)
                perr("data track %d cannot come from a WAVE file", n);
        } else if (!strcmp(kw, "INDEX")) {
            int n;
            int32_t tm;
            if (!t) { perr("INDEX outside of a track"); continue; }
            if (!word(&p, arg2, sizeof arg2) || (n = atoi(arg2)) < 0 || n > 99) {
                perr("invalid index number"); continue;
            }
            if (!word(&p, arg, sizeof arg) || parse_time(arg, &tm)) { perr("invalid time"); continue; }
            if (n > 0 && !t->has[n - 1] && !(n == 1)) perr("index %d without index %d", n, n - 1);
            if (t->has[n]) { perr("duplicate index %d", n); continue; }
            t->has[n] = 1;
            t->idx[n] = tm;
            if (n + 1 > t->nidx) t->nidx = n + 1;
        } else if (!strcmp(kw, "PREGAP") || !strcmp(kw, "POSTGAP")) {
            int32_t tm;
            if (!t) { perr("%s outside of a track", kw); continue; }
            if (!word(&p, arg, sizeof arg) || parse_time(arg, &tm)) { perr("invalid time"); continue; }
            if (kw[1] == 'R') t->pregap_gen = tm;
            else { t->postgap_gen = tm; t->postgap_set = 1; }
        } else if (!strcmp(kw, "ISRC")) {
            if (!t) { perr("ISRC outside of a track"); continue; }
            if (!word(&p, arg, sizeof arg) || !isrc_ok(arg)) { perr("invalid ISRC"); continue; }
            memcpy(t->isrc, arg, 13);
        } else if (!strcmp(kw, "FLAGS")) {
            if (!t) { perr("FLAGS outside of a track"); continue; }
            while (word(&p, arg2, sizeof arg2)) {
                if (!strcasecmp(arg2, "PRE")) t->flags |= 1;
                else if (!strcasecmp(arg2, "DCP")) t->flags |= 2;
                else if (!strcasecmp(arg2, "4CH")) t->flags |= 8;
                else if (!strcasecmp(arg2, "SCMS")) t->scms = 1;
                else if (!strcasecmp(arg2, "DATA")) { /* implied by track mode */ }
                else perr("unknown flag '%s'", arg2);
            }
            if ((t->flags & 2) && t->scms) perr("DCP and SCMS are mutually exclusive");
        } else if ((slot = cdt_slot(cs, t, kw)) != NULL) {
            if (!word(&p, arg, sizeof arg)) { perr("%s needs an argument", kw); continue; }
            free(*slot);
            *slot = strdup(arg);
        } else if (!strcmp(kw, "SONGWRITER") || !strcmp(kw, "DISC_ID") || !strcmp(kw, "UPC_EAN")) {
            /* handled above / ignored */
        } else {
            pwarn("ignoring unknown command '%s'", kw);
        }
    }
    if (fp != stdin) fclose(fp);
    cur_line = 0;
    if (!cs->ntracks) perr("no tracks found");
    for (int i = 0; i < cs->ntracks; i++) {
        cue_track *tr = &cs->tracks[i];
        if (!tr->has[1]) perr("track %d has no INDEX 01", tr->number);
        for (int k = 1; k < tr->nidx; k++)
            if (tr->has[k] && tr->has[k - 1] && tr->idx[k] <= tr->idx[k - 1])
                perr("track %d: index %d is not after index %d", tr->number, k, k - 1);
        if (tr->has[0] && tr->has[1] && tr->idx[0] >= tr->idx[1])
            perr("track %d: INDEX 00 must be before INDEX 01", tr->number);
    }
    cs->nsessions = session;
    return nerrors ? -1 : 0;
}

/* Compute absolute disc positions. Sector 0 of session 1 is the first
 * sector after the lead-in (MSF 00:00:00, LBA -150). */
int cue_layout(cue_sheet *cs, int auto_postgap, int allow_short)
{
    int i, s;
    int32_t cur = 0;
    nerrors = 0;
    cur_line = 0;

    for (i = 0; i < cs->ntracks; i++) {
        cue_track *t = &cs->tracks[i];
        cue_file *f = &cs->files[t->file];
        int ss = sector_size(t->mode);
        int32_t first = t->has[0] ? t->idx[0] : t->idx[1];
        int32_t end_frame;
        int64_t end_byte;
        int k, first_in_session = (i == 0 || cs->tracks[i - 1].session != t->session);

        /* byte position of this track's first frame inside its file */
        if (i > 0 && cs->tracks[i - 1].file == t->file) {
            cue_track *pt = &cs->tracks[i - 1];
            int32_t pfirst = pt->has[0] ? pt->idx[0] : pt->idx[1];
            if (first < pfirst) { perr("track %d starts before track %d", t->number, pt->number); continue; }
            t->file_byte_start = pt->file_byte_start + (int64_t)(first - pfirst) * sector_size(pt->mode);
            pt->file_frames = first - pfirst;
        } else {
            t->file_byte_start = (int64_t)first * ss;
        }
        /* end of track = next track's start in the same file, else EOF */
        if (i + 1 < cs->ntracks && cs->tracks[i + 1].file == t->file) {
            cue_track *nt = &cs->tracks[i + 1];
            end_frame = (nt->has[0] ? nt->idx[0] : nt->idx[1]);
            t->file_frames = end_frame - first;
        } else {
            end_byte = f->data_size;
            if (end_byte < t->file_byte_start) { perr("track %d starts beyond end of '%s'", t->number, f->path); continue; }
            t->file_frames = (int32_t)((end_byte - t->file_byte_start + ss - 1) / ss);
            if ((end_byte - t->file_byte_start) % ss) {
                if (is_data(t->mode))
                    perr("track %d: '%s' is not a whole number of %d byte sectors", t->number, f->path, ss);
                else
                    fprintf(stderr, "warning: track %d: audio does not end on a sector boundary, padding with silence\n", t->number);
            }
        }

        if (first_in_session) {
            if (t->session > 1) {
                /* Blue Book: first lead-out 6750 sectors, later ones 2250;
                 * every further lead-in 4500 sectors. */
                cs->leadout[t->session - 1] = cur;
                cur += (t->session == 2 ? 6750 : 2250);
                cs->leadin[t->session] = cur;
                cur += 4500;
            }
            /* first track of a session needs a 2 second pre-gap */
            int32_t have = t->pregap_gen + (t->idx[1] - first);
            t->lead_pad = have < 150 ? 150 - have : 0;
            if (i == 0 && t->idx[1] - first > 150)
                fprintf(stderr, "warning: track 1 starts after 00:02:00 (pre-gap %d sectors)\n", have);
        } else {
            const cue_track *pt = &cs->tracks[i - 1];
            int32_t have = t->pregap_gen + (t->idx[1] - first);
            if (!is_data(t->mode) && is_data(pt->mode) && have < 150) {
                /* audio after data: 2 s of generated silence before INDEX 01.
                 * Players find the track through the TOC, so nothing moves
                 * that anything addresses by sector. */
                t->lead_pad = 150 - have;
                fprintf(stderr, "note: track %d (audio after data): added %d sectors of silent pre-gap\n",
                        t->number, t->lead_pad);
            } else if (is_data(t->mode) && !is_data(pt->mode) && have < 150) {
                fprintf(stderr, "warning: track %d changes from audio to data with less than 2 s pre-gap\n", t->number);
            } else if (is_data(t->mode) && is_data(pt->mode) && have < 150 &&
                       (t->mode == TM_MODE1_2048 || t->mode == TM_MODE1_2352) !=
                       (pt->mode == TM_MODE1_2048 || pt->mode == TM_MODE1_2352)) {
                fprintf(stderr, "warning: track %d changes data mode (%s -> %s) with %d sectors of pre-gap"
                        " (Yellow Book: 150); kept, so data sector addresses do not move\n",
                        t->number, mode_name(pt->mode), mode_name(t->mode), have);
            }
        }

        if (is_data(t->mode) && auto_postgap && !t->postgap_set &&
            (i + 1 == cs->ntracks || cs->tracks[i + 1].session != t->session ||
             !is_data(cs->tracks[i + 1].mode))) {
            /* Yellow/Blue Book: a data track followed by audio or by the
             * lead-out gets a 2 second post-gap. Written explicitly so
             * the plant cannot "assume" it. */
            t->postgap_gen = 150;
        }

        t->abs_start = cur;
        cur += t->lead_pad + t->pregap_gen;
        for (k = 0; k < t->nidx; k++)
            if (t->has[k]) t->abs_idx[k] = cur + (t->idx[k] - first);
        if (!t->has[0] && t->lead_pad + t->pregap_gen > 0) {
            t->has[0] = 1;
            t->abs_idx[0] = t->abs_start;
        }
        cur += t->file_frames + t->postgap_gen;
        t->abs_end = cur;
        if (t->file_frames <= 0)
            perr("track %d is empty", t->number);
        else if (t->abs_end - t->abs_idx[1] < 300) {
            if (allow_short)
                fprintf(stderr, "warning: track %d is %d sectors, shorter than 4 seconds (300 sectors)\n",
                        t->number, t->abs_end - t->abs_idx[1]);
            else
                perr("track %d is shorter than 4 seconds (%d sectors; --allow-short-tracks to accept)",
                     t->number, t->abs_end - t->abs_idx[1]);
        }
    }
    for (s = 1; s <= cs->nsessions; s++) {
        if (s == cs->nsessions) cs->leadout[s] = cur;
    }
    if (cur > 450000 - 6750)
        fprintf(stderr, "warning: program length %d sectors exceeds 99 minutes\n", cur);
    return nerrors ? -1 : 0;
}

void cue_summary(const cue_sheet *cs, FILE *o)
{
    int i, k, m, s, f;
    fprintf(o, "Sessions: %d  Tracks: %d", cs->nsessions, cs->ntracks);
    if (cs->catalog[0]) fprintf(o, "  UPC/EAN: %s", cs->catalog);
    fputc('\n', o);
    if (cs->cdt[CDT_TITLE]) fprintf(o, "Title:     %s\n", cs->cdt[CDT_TITLE]);
    if (cs->cdt[CDT_PERFORMER]) fprintf(o, "Performer: %s\n", cs->cdt[CDT_PERFORMER]);
    fprintf(o, "Ses Trk Mode        Index Start      Length    ISRC          Flags\n");
    for (i = 0; i < cs->ntracks; i++) {
        const cue_track *t = &cs->tracks[i];
        for (k = 0; k < t->nidx; k++) {
            if (!t->has[k]) continue;
            msf(t->abs_idx[k], &m, &s, &f);
            if (k == 0 || (k == 1 && !t->has[0])) {
                int32_t len = t->abs_end - t->abs_idx[1];
                int lm, ls, lf;
                msf(len, &lm, &ls, &lf);
                fprintf(o, "%3d  %02d %-11s %02d    %02d:%02d:%02d   %02d:%02d:%02d  %-12s  %s%s%s%s%s\n",
                        t->session, t->number, mode_name(t->mode), k, m, s, f, lm, ls, lf,
                        t->isrc, (t->flags & 4) ? "DATA " : "", (t->flags & 1) ? "PRE " : "",
                        (t->flags & 2) ? "DCP " : "", (t->flags & 8) ? "4CH " : "", t->scms ? "SCMS" : "");
            } else {
                fprintf(o, "             %-11s %02d    %02d:%02d:%02d\n", "", k, m, s, f);
            }
        }
        if (t->postgap_gen) fprintf(o, "             post-gap %d sectors\n", t->postgap_gen);
        if (i + 1 == cs->ntracks || cs->tracks[i + 1].session != t->session) {
            msf(cs->leadout[t->session], &m, &s, &f);
            fprintf(o, "%3d  AA lead-out          %02d:%02d:%02d\n", t->session, m, s, f);
        }
    }
}

void cue_free(cue_sheet *cs)
{
    int i, k;
    for (k = 0; k < CDT_FIELDS; k++) free(cs->cdt[k]);
    for (i = 0; i < cs->ntracks; i++)
        for (k = 0; k < CDT_FIELDS; k++) free(cs->tracks[i].cdt[k]);
}
