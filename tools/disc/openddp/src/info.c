/* info.c - display and verify a DDP fileset.
 * SPDX-License-Identifier: MIT
 */
#include "openddp.h"
#include "cdtext.h"
#include "ecc.h"
#include "md5.h"
#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

static int readfile(const char *dir, const char *name, uint8_t **buf, long *len)
{
    char p[4200];
    FILE *fp;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    if (!(fp = fopen(p, "rb"))) return -1;
    fseek(fp, 0, SEEK_END);
    *len = ftell(fp);
    rewind(fp);
    *buf = malloc((size_t)*len + 1);
    if (!*buf || fread(*buf, 1, (size_t)*len, fp) != (size_t)*len) { fclose(fp); return -1; }
    fclose(fp);
    return 0;
}

static void trim(char *out, const uint8_t *in, int n)
{
    memcpy(out, in, (size_t)n);
    out[n] = 0;
    while (n && out[n - 1] == ' ') out[--n] = 0;
}

static long num(const uint8_t *in, int n)
{
    char b[32];
    trim(b, in, n);
    return b[0] ? strtol(b, NULL, 10) : -1;
}

static int verify_md5(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int bad = 0, checked = 0, files = 0;
    if (!d) return -1;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        uint8_t *buf;
        long len;
        char *line, *save;
        if (l < 4 || strcasecmp(e->d_name + l - 4, ".md5")) continue;
        if (readfile(dir, e->d_name, &buf, &len)) continue;
        files++;
        buf[len] = 0;
        printf("Checksums from %s:\n", e->d_name);
        for (line = strtok_r((char *)buf, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            char hex[33], got[33], name[512], p[4800];
            uint8_t blk[65536], dg[16];
            md5_ctx c;
            size_t r;
            FILE *fp;
            if (sscanf(line, "%32[0-9a-fA-F] %511[^\n]", hex, name) != 2) continue;
            char *nm = name;
            while (*nm == ' ' || *nm == '*') nm++;
            snprintf(p, sizeof p, "%s/%s", dir, nm);
            if (!(fp = fopen(p, "rb"))) { printf("  %-16s MISSING\n", nm); bad++; continue; }
            md5_init(&c);
            while ((r = fread(blk, 1, sizeof blk, fp)) > 0) md5_update(&c, blk, r);
            fclose(fp);
            md5_final(&c, dg);
            md5_hex(dg, got);
            for (char *h = hex; *h; h++) *h = (char)tolower((unsigned char)*h);
            printf("  %-16s %s\n", nm, strcmp(hex, got) ? "FAILED" : "OK");
            bad += strcmp(hex, got) != 0;
            checked++;
        }
        free(buf);
    }
    closedir(d);
    if (!files) printf("No MD5 checksum file found.\n");
    return bad ? 1 : 0;
}

int ddp_info(const char *dir, int verify)
{
    uint8_t *id, *ms, *pq;
    long idl, msl, pql;
    char a[64], b[64], c[64], d[64], e[64];
    long i;
    int rc = 0;

    if (readfile(dir, "DDPID", &id, &idl) || idl < 128) {
        fprintf(stderr, "%s: no valid DDPID\n", dir);
        return 1;
    }
    trim(a, id, 8); trim(b, id + 8, 13); trim(c, id + 38, 48); trim(d, id + 87, 2);
    printf("DDPID:     %s\nUPC/EAN:   %s\nMaster ID: %s\nType:      %s\n\n", a, b, c, d);

    if (readfile(dir, "DDPMS", &ms, &msl)) { fprintf(stderr, "no DDPMS\n"); return 1; }
    printf("Map stream:\n  Type CDM SSM File              Start    Length   Pre2 Post New\n");
    for (i = 0; i + 128 <= msl; i += 128) {
        uint8_t *r = ms + i;
        if (memcmp(r, "VVVM", 4)) { printf("  bad packet at %ld\n", i); rc = 1; continue; }
        trim(a, r + 4, 2); trim(b, r + 0x26, 2); trim(c, r + 0x4A, 17);
        trim(d, r + 0x16, 8); trim(e, r + 0x2E, 4);
        {
            char pst[8];
            trim(pst, r + 0x32, 4);
            printf("  %-4s %-3s %-3c %-17s %8s %8ld %4s %4s %s\n", a, b, r[0x28] == ' ' ? '-' : r[0x28], c, d,
                   num(r + 0x0E, 8), e, pst, r[0x5B] == '1' ? "yes" : "");
        }
    }

    if (!readfile(dir, "PQDESCR", &pq, &pql)) {
        printf("\nSubcode descriptor:\n  Tk Ix A-time    CA ISRC         UPC/EAN\n");
        for (i = 0; i + 64 <= pql; i += 64) {
            uint8_t *r = pq + i;
            trim(a, r + 4, 2); trim(b, r + 6, 2); trim(c, r + 16, 2);
            trim(d, r + 20, 12); trim(e, r + 32, 13);
            printf("  %s %s %.2s:%.2s:%.2s  %s %-12s %s\n", a, b, r + 10, r + 12, r + 14, c, d, e);
        }
        free(pq);
    }

    {
        uint8_t *ct;
        long cl;
        if (!readfile(dir, "CDTEXT.BIN", &ct, &cl)) {
            int bad = 0;
            for (i = 0; i + 18 <= cl; i += 18)
                if (cdtext_crc(ct + i, 16) != (uint16_t)(ct[i + 16] << 8 | ct[i + 17])) bad++;
            printf("\nCD-Text: %ld packs, %d CRC errors\n", cl / 18, bad);
            if (bad) rc = 1;
            free(ct);
        }
    }

    /* every main data stream: file size against DSL; data sectors: EDC and address */
    for (i = 0; i + 128 <= msl; i += 128) {
        uint8_t *r = ms + i;
        char mode[3], name[18], p[4200];
        uint8_t sec[2352];
        long n = 0, badedc = 0, badaddr = 0, start = num(r + 0x16, 8), dsl = num(r + 0x0E, 8);
        int bs = r[0x28] == '0' ? 2048 : 2352;
        FILE *fp;
        trim(mode, r + 0x26, 2);
        trim(name, r + 0x4A, 17);
        if (memcmp(r + 4, "D0", 2)) continue;
        snprintf(p, sizeof p, "%s/%s", dir, name);
        if (!(fp = fopen(p, "rb"))) { printf("\nmissing %s\n", name); rc = 1; continue; }
        while (fread(sec, 1, (size_t)bs, fp) == (size_t)bs) {
            if (bs == 2352 && strcmp(mode, "DA")) {
                if (cd_check_edc(sec) == 0) badedc++;
                if (cd_header_lba(sec) != start + n - 150) badaddr++;
            }
            n++;
        }
        fclose(fp);
        printf("\n%s: %ld sectors of %d bytes (DSL %ld)", name, n, bs, dsl);
        if (n != dsl) { printf(" LENGTH MISMATCH"); rc = 1; }
        if (bs == 2352 && strcmp(mode, "DA")) {
            printf(", %ld EDC errors, %ld address errors", badedc, badaddr);
            if (badedc || badaddr) rc = 1;
        }
        printf("\n");
    }
    free(id);
    free(ms);
    if (verify) {
        printf("\n");
        if (verify_md5(dir)) rc = 1;
    }
    return rc;
}
