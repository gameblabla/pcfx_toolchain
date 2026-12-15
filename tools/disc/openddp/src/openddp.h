/* openddp.h - shared definitions.
 * SPDX-License-Identifier: MIT
 */
#ifndef OPENDDP_H
#define OPENDDP_H

#include <stdint.h>
#include <stdio.h>
#include "cdtext.h"

#define OPENDDP_VERSION "0.9.0"

#define MAX_TRACKS   99
#define MAX_INDEX    100
#define MAX_FILES    99
#define MAX_SESSIONS 9

enum track_mode {
    TM_AUDIO,       /* 2352, CD-DA */
    TM_MODE1_2048,  /* user data only, encode Mode 1 */
    TM_MODE1_2352,  /* raw Mode 1 sectors */
    TM_MODE2_2048,  /* user data only, encode CD-ROM XA Mode 2 Form 1 */
    TM_MODE2_2336,  /* sub-header + data, encode Mode 2 */
    TM_MODE2_2352   /* raw Mode 2 sectors */
};

enum file_type { FT_BINARY, FT_MOTOROLA, FT_WAVE };

typedef struct {
    char path[4096];
    enum file_type type;
    int64_t data_offset;  /* start of audio/data bytes inside file */
    int64_t data_size;
} cue_file;

typedef struct {
    int number;
    enum track_mode mode;
    int session;          /* 1-based */
    int file;             /* index into files */
    int flags;            /* CTL bits: 1 PRE, 2 DCP, 8 4CH */
    int scms;
    char isrc[13];
    int nidx;             /* indexes present: idx[i] valid when has[i] */
    int has[MAX_INDEX];
    int32_t idx[MAX_INDEX];   /* cue offsets (frames, file-relative) */
    int32_t pregap_gen;   /* PREGAP: generated sectors */
    int32_t postgap_gen;  /* POSTGAP: generated sectors */
    int postgap_set;
    char *cdt[CDT_FIELDS];

    /* computed layout */
    int64_t file_byte_start;  /* byte offset of first index in file */
    int32_t file_frames;      /* frames taken from file */
    int32_t lead_pad;         /* extra generated pregap (track 1 / session) */
    int32_t abs_start;        /* first sector (generated pregap) */
    int32_t abs_idx[MAX_INDEX];
    int32_t abs_end;          /* one past last sector incl. postgap */
} cue_track;

typedef struct {
    char catalog[14];
    char *cdt[CDT_FIELDS];
    char cdtextfile[4096];
    cue_file files[MAX_FILES];
    int nfiles;
    cue_track tracks[MAX_TRACKS];
    int ntracks;
    int nsessions;
    int32_t leadout[MAX_SESSIONS + 1];  /* per session */
    int32_t leadin[MAX_SESSIONS + 1];   /* lead-in start, sessions >= 2 */
} cue_sheet;

int cue_parse(const char *path, cue_sheet *cs);
int cue_layout(cue_sheet *cs, int auto_postgap, int allow_short);
void cue_summary(const cue_sheet *cs, FILE *out);
void cue_free(cue_sheet *cs);

int sector_size(enum track_mode m);
int is_data(enum track_mode m);
const char *mode_name(enum track_mode m);

void msf(int32_t frames, int *m, int *s, int *f);

void warnx_(const char *fmt, ...);
void errx_(const char *fmt, ...);

int ddp_info(const char *dir, int verify);

#endif
