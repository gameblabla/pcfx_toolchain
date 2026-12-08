/* icache layout optimiser (tools/icache/layout.py drives it; see there for the file formats and the overall method).
 *
 * Cache model: direct mapped, NSETS blocks of BB bytes, every block split into BB/SB sub-blocks with one valid bit each; a tag miss replaces the block and
 * invalidates its other sub-blocks (the V810: 128 x 8 bytes, 2 x 4-byte sub-blocks; --sets/--block/--sub change the geometry). Only (address mod cache size)
 * of every code unit matters, so a layout is one offset per unit.
 *
 * Events are (unit << 18 | halfword offset in the unit) in time order. Per segment (one trace, or one half of it) the stream is first compressed
 * LOSSLESSLY: an exactly periodic run of n iterations (period p events) becomes iteration 1 (weight 1) + iteration 2 (weight n-1) + the leftover
 * prefix, because every iteration from the second on misses exactly as often as the second. That makes long rasteriser traces tractable.
 *
 * Search: coordinate descent (each unit in turn moves to the offset that adds the fewest weighted misses given the others; sets are independent, so a move
 * only re-simulates the sets the unit touches; candidate offsets are evaluated in parallel), repeated from the current layout and then from random
 * layouts (multi-start), then iterated local search (kick a few units, re-descend, keep when better). Only "train" segments drive the search; every
 * segment is evaluated before and after, which is how the driver reports held-out gains.
 *
 * usage: layout_opt ev.bin units.bin segs.txt out.txt [--passes N] [--seconds S] [--seed N] [--compress P] [--sets N] [--block B] [--sub B] [--keep-current]
 *   segs.txt  one line per segment: start end weight train      (event index range in ev.bin, integer weight, 1 = used by the search)
 *   units.bin uint32 quadruplets per unit: size_bytes | 0x80000000 (fixed: never moved), first allowed offset (original address mod step), original offset mod cache size, step (alignment)
 *   out.txt   "unit offset" lines; out.txt.stats (per segment before/after misses), out.txt.misses ("unit misses events"), out.txt.pairs ("victim evictor count")
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <omp.h>

#define UBITS 18u                                   /* events: unit << 18 | halfword offset */
typedef struct { uint32_t t, line, w; } Ent;        /* line = (tag << 3) | sub-block; w = weight */

static int NSETS = 128, BB = 8, SBB = 8, NSUB = 1, CACHE = 1024, SETSHIFT = 7, BBSH = 3, SBSH = 3;  /* DIAG12: a miss fills the whole line */
static uint32_t *aev, *aw;                          /* all (compressed) events and weights, segments back to back */
static size_t AN;
typedef struct { size_t off, len; long weight; int train; size_t raw; } Seg;
static Seg *seg; static int nseg;
static uint32_t *ev, *ew; static size_t N;          /* training events (train segments concatenated) */
static uint32_t *usize, *ures, *uorg, *ustep; static int nu;
static int *ofs; static char *ufixed;
static long *ucnt;

static inline uint32_t mk_line(int u, int o, uint32_t off2, int *set) {
    const uint32_t a = (uint32_t)o + 2u * off2;
    const uint32_t blk = a >> BBSH;
    *set = (int)(blk & (uint32_t)(NSETS - 1));
    return ((((uint32_t)u << 10) + (blk >> SETSHIFT)) << 3) | ((a & (uint32_t)(BB - 1)) >> SBSH);
}
/* weighted misses of one set's event sequence */
static inline long sim(const Ent *e, size_t n) {
    uint32_t tag = 0xFFFFFFFFu; unsigned mask = 0; long m = 0;
    for (size_t i = 0; i < n; i++) {
        const uint32_t tg = e[i].line >> 3, sb = e[i].line & 7;
        if (tg == tag) { if ((mask >> sb) & 1) continue; m += e[i].w; mask |= 1u << sb; }
        else { tag = tg; m += e[i].w; mask = 1u << sb; }
    }
    return m;
}
static long total_cost(void) {
    static Ent *sq[256]; static size_t cap[256];
    size_t cnt[256] = {0}, fill[256] = {0};
    for (size_t t = 0; t < N; t++) { int s; mk_line(ev[t] >> UBITS, ofs[ev[t] >> UBITS], ev[t] & ((1u << UBITS) - 1), &s); cnt[s]++; }
    for (int s = 0; s < NSETS; s++) if (cap[s] < cnt[s] + 1) { cap[s] = cnt[s] + 1; sq[s] = realloc(sq[s], cap[s] * sizeof(Ent)); }
    for (size_t t = 0; t < N; t++) { int s; uint32_t l = mk_line(ev[t] >> UBITS, ofs[ev[t] >> UBITS], ev[t] & ((1u << UBITS) - 1), &s); sq[s][fill[s]].t = (uint32_t)t; sq[s][fill[s]].w = ew[t]; sq[s][fill[s]++].line = l; }
    long m = 0;
    for (int s = 0; s < NSETS; s++) m += sim(sq[s], cnt[s]);
    return m;
}
/* sequential evaluation of one segment from a cold cache (weights per event; the segment weight is NOT applied) */
static long eval_seg(const Seg *g, long *tagm, long *subm) {
    uint32_t tag[256]; unsigned mask[256]; long m = 0, tm = 0;
    for (int s = 0; s < NSETS; s++) { tag[s] = 0xFFFFFFFFu; mask[s] = 0; }
    for (size_t t = g->off; t < g->off + g->len; t++) {
        const int u = aev[t] >> UBITS; int s; const uint32_t l = mk_line(u, ofs[u], aev[t] & ((1u << UBITS) - 1), &s);
        const uint32_t tg = l >> 3, sb = l & 7;
        if (tg == tag[s]) { if (!((mask[s] >> sb) & 1)) { m += aw[t]; mask[s] |= 1u << sb; } }
        else { tag[s] = tg; m += aw[t]; tm += aw[t]; mask[s] = 1u << sb; }
    }
    if (tagm) *tagm = tm;
    if (subm) *subm = m - tm;
    return m;
}

/* ---- lossless loop folding ---- */
static size_t compress_seg(const uint32_t *in, size_t n, uint32_t *out, uint32_t *ow, int P) {
    size_t o = 0, i = 0, rawstart = 0;
    if (P < 1) { memcpy(out, in, n * 4); for (size_t k = 0; k < n; k++) ow[k] = 1; return n; }
    uint32_t *run = calloc((size_t)P + 1, 4);
    while (i < n) {
        const uint32_t x = in[i];
        const int pm = (size_t)P < i ? P : (int)i;
        for (int p = 1; p <= pm; p++) run[p] = (in[i - p] == x) ? run[p] + 1 : 0;
        out[o] = x; ow[o++] = 1; i++;
        int found = 0;
        for (int p = 1; p <= pm; p++) if (run[p] >= 2u * (unsigned)p && i >= rawstart + 3u * (unsigned)p) { found = p; break; }
        if (!found) continue;
        const size_t p = (size_t)found; size_t j = i;
        while (j < n && in[j] == in[j - p]) j++;
        const size_t L = 3 * p + (j - i), iters = L / p, rem = L % p;
        o -= p;                                              /* drop the third period */
        for (size_t k = 0; k < p; k++) ow[o - p + k] += (uint32_t)(iters - 2);      /* the second carries iterations 2..n */
        for (size_t k = 0; k < rem; k++) { out[o] = in[j - rem + k]; ow[o++] = 1; }
        i = j; rawstart = i; memset(run, 0, ((size_t)P + 1) * 4);
    }
    free(run);
    return o;
}

/* other units' events per set (rebuilt for every moving unit), the moving unit's events */
static Ent *oth[256]; static size_t ocnt[256], ocap[256]; static long obase[256];
static Ent *ue; static size_t nue, uecap;
typedef struct { Ent *b; size_t bc[256], bo[256]; size_t bcap; Ent *m; size_t mcap; } Thr;
static Thr *thr; static int nthr;

static long optimise_unit(int u, long *cur_added) {
    memset(ocnt, 0, sizeof ocnt);
    nue = 0;
    for (size_t t = 0; t < N; t++) { const int uu = ev[t] >> UBITS; if (uu == u) { nue++; continue; } int s; mk_line(uu, ofs[uu], ev[t] & ((1u << UBITS) - 1), &s); ocnt[s]++; }
    size_t mx = 0;
    for (int s = 0; s < NSETS; s++) { if (ocap[s] < ocnt[s] + 1) { ocap[s] = ocnt[s] + 1; oth[s] = realloc(oth[s], ocap[s] * sizeof(Ent)); } if (ocnt[s] > mx) mx = ocnt[s]; }
    size_t of[256] = {0};
    if (uecap < nue + 1) { uecap = nue + 1; ue = realloc(ue, uecap * sizeof(Ent)); }
    size_t k = 0;
    for (size_t t = 0; t < N; t++) {
        const int uu = ev[t] >> UBITS;
        if (uu == u) { ue[k].t = (uint32_t)t; ue[k].w = ew[t]; ue[k++].line = ev[t] & ((1u << UBITS) - 1); continue; }
        int s; uint32_t l = mk_line(uu, ofs[uu], ev[t] & ((1u << UBITS) - 1), &s); oth[s][of[s]].t = (uint32_t)t; oth[s][of[s]].w = ew[t]; oth[s][of[s]++].line = l;
    }
    for (int s = 0; s < NSETS; s++) obase[s] = sim(oth[s], ocnt[s]);
    *cur_added = 0;
    if (!nue) return 0;
    const int o0 = (int)ures[u], ncand = (CACHE - o0 + (int)ustep[u] - 1) / (int)ustep[u];
    long *added = malloc((size_t)ncand * sizeof(long));
    #pragma omp parallel
    {
        Thr *T = &thr[omp_get_thread_num()];
        if (T->mcap < mx + nue + 1) { T->mcap = mx + nue + 1; T->m = realloc(T->m, T->mcap * sizeof(Ent)); }
        if (T->bcap < nue + 1) { T->bcap = nue + 1; T->b = realloc(T->b, T->bcap * sizeof(Ent)); }
        #pragma omp for schedule(dynamic, 4)
        for (int c = 0; c < ncand; c++) {
            const int o = o0 + (int)ustep[u] * c;
            memset(T->bc, 0, sizeof T->bc);
            for (size_t i = 0; i < nue; i++) { int s; mk_line(u, o, ue[i].line, &s); T->bc[s]++; }
            size_t acc = 0;
            for (int s = 0; s < NSETS; s++) { T->bo[s] = acc; acc += T->bc[s]; }
            size_t fl[256]; memcpy(fl, T->bo, sizeof fl);
            for (size_t i = 0; i < nue; i++) { int s; uint32_t l = mk_line(u, o, ue[i].line, &s); T->b[fl[s]].t = ue[i].t; T->b[fl[s]].w = ue[i].w; T->b[fl[s]++].line = l; }
            long add = 0;
            for (int s = 0; s < NSETS; s++) {
                if (!T->bc[s]) continue;
                const Ent *B = T->b + T->bo[s]; const size_t nb = T->bc[s]; const Ent *A = oth[s]; const size_t na = ocnt[s]; size_t a = 0, b = 0;
                uint32_t tag = 0xFFFFFFFFu; unsigned mask = 0; long m = 0;
                while (a < na || b < nb) {
                    Ent e;
                    if (b >= nb || (a < na && A[a].t < B[b].t)) e = A[a++]; else e = B[b++];
                    const uint32_t tg = e.line >> 3, sb = e.line & 7;
                    if (tg == tag) { if ((mask >> sb) & 1) continue; m += e.w; mask |= 1u << sb; }
                    else { tag = tg; m += e.w; mask = 1u << sb; }
                }
                add += m - obase[s];
            }
            added[c] = add;
        }
    }
    long best = -1; int bo = ofs[u]; long curv = -1;
    for (int c = 0; c < ncand; c++) {
        const int o = o0 + (int)ustep[u] * c;
        if (o == ofs[u]) curv = added[c];
        if (best < 0 || added[c] < best || (added[c] == best && o == ofs[u])) { best = added[c]; bo = o; }
    }
    free(added);
    *cur_added = curv;
    if (curv >= 0 && best < curv) { ofs[u] = bo; return curv - best; }
    return 0;
}

static uint64_t rng_s = 88172645463325252ull;
static uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17; return (uint32_t)(rng_s >> 11); }

static void *slurp(const char *fn, size_t *bytes) {
    FILE *f = fopen(fn, "rb"); if (!f) { perror(fn); exit(1); }
    fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    void *p = malloc(n + 4); if (fread(p, 1, n, f) != n) { perror(fn); exit(1); } fclose(f); *bytes = n; return p;
}

int main(int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "usage: layout_opt ev.bin units.bin segs.txt out.txt [--passes N] [--seconds S] [--seed N] [--compress P] [--sets N] [--block B] [--sub B]\n"); return 1; }
    int passes = 3, P = 256; double secs = 0; int keep_current = 0;
    for (int i = 5; i < argc; i++) {
        if (!strcmp(argv[i], "--passes") && i + 1 < argc) passes = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) secs = atof(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) rng_s ^= (uint64_t)atoll(argv[++i]) * 0x9E3779B97F4A7C15ull;
        else if (!strcmp(argv[i], "--compress") && i + 1 < argc) P = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sets") && i + 1 < argc) NSETS = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--block") && i + 1 < argc) BB = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sub") && i + 1 < argc) SBB = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--keep-current")) keep_current = 1;
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 1; }
    }
    if (NSETS > 256 || (NSETS & (NSETS - 1)) || (BB & (BB - 1)) || (SBB & (SBB - 1)) || BB % SBB || BB / SBB > 8) { fprintf(stderr, "unsupported cache geometry\n"); return 1; }
    NSUB = BB / SBB; CACHE = NSETS * BB; SETSHIFT = 0; while ((1 << SETSHIFT) < NSETS) SETSHIFT++;
    BBSH = 0; while ((1 << BBSH) < BB) BBSH++;
    SBSH = 0; while ((1 << SBSH) < SBB) SBSH++;
    size_t bytes;
    uint32_t *rawev = slurp(argv[1], &bytes); const size_t RN = bytes / 4;
    uint32_t *ub = slurp(argv[2], &bytes); nu = (int)(bytes / 16);
    usize = malloc(nu * 4); ures = malloc(nu * 4); uorg = malloc(nu * 4); ustep = malloc(nu * 4); ofs = malloc(nu * sizeof(int)); ucnt = calloc(nu, sizeof(long)); ufixed = calloc(nu, 1);
    for (int i = 0; i < nu; i++) { ufixed[i] = (char)(ub[4 * i] >> 31); usize[i] = ub[4 * i] & 0x7FFFFFFFu; ures[i] = ub[4 * i + 1]; uorg[i] = ub[4 * i + 2]; ustep[i] = ub[4 * i + 3]; ofs[i] = (int)uorg[i]; }
    {   /* segments */
        FILE *f = fopen(argv[3], "r"); if (!f) { perror(argv[3]); return 1; }
        unsigned long long a, b; long w; int tr; nseg = 0; seg = NULL;
        while (fscanf(f, "%llu %llu %ld %d", &a, &b, &w, &tr) == 4) { seg = realloc(seg, (nseg + 1) * sizeof(Seg)); seg[nseg].raw = a; seg[nseg].len = b - a; seg[nseg].weight = w; seg[nseg].train = tr; nseg++; }
        fclose(f);
    }
    aev = malloc((RN + 1) * 4); aw = malloc((RN + 1) * 4); AN = 0;
    for (int g = 0; g < nseg; g++) {
        if (seg[g].raw + seg[g].len > RN) { fprintf(stderr, "segment %d out of range\n", g); return 1; }
        seg[g].off = AN; seg[g].len = compress_seg(rawev + seg[g].raw, seg[g].len, aev + AN, aw + AN, P); AN += seg[g].len;
    }
    free(rawev);
    ev = malloc((AN + 1) * 4); ew = malloc((AN + 1) * 4); N = 0;
    for (int g = 0; g < nseg; g++) if (seg[g].train) for (size_t k = 0; k < seg[g].len; k++) {
        ev[N] = aev[seg[g].off + k]; ew[N] = (uint32_t)((long)aw[seg[g].off + k] * seg[g].weight); N++;
    }
    for (size_t t = 0; t < N; t++) ucnt[ev[t] >> UBITS] += ew[t];
    nthr = omp_get_max_threads(); thr = calloc((size_t)nthr, sizeof(Thr));
    int *order = malloc(nu * sizeof(int)); int nord = 0;
    for (int i = 0; i < nu; i++) if (ucnt[i] && !ufixed[i]) order[nord++] = i;
    for (int i = 0; i < nord; i++) for (int j = i + 1; j < nord; j++) if (ucnt[order[j]] > ucnt[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
    long *base_m = calloc(nseg, sizeof(long));
    for (int g = 0; g < nseg; g++) base_m[g] = eval_seg(&seg[g], NULL, NULL);
    long c0 = total_cost();
    fprintf(stderr, "segments %d, events kept %zu (train %zu), units %d (%d active), initial weighted misses %ld, %d threads, compress period <= %d\n", nseg, AN, N, nu, nord, c0, nthr, P);
    long best = 1L << 60; int *bofs = malloc(nu * sizeof(int));
    const time_t t0 = time(NULL); int trial = 0;
    if (N && nord) {
        /* multi-start: the first descent starts from the current layout, the later ones from random offsets; every descent runs until it stops gaining
         * (at most `passes` sweeps); the best result is kept; remaining time goes to kick-and-redescend refinement of it */
        for (int start = 0; ; start++) {
            if (start > 0) for (int i = 0; i < nord; i++) { const int u = order[i]; const int n = (CACHE - (int)ures[u] + (int)ustep[u] - 1) / (int)ustep[u]; ofs[u] = (int)ures[u] + (int)ustep[u] * (int)(rnd() % (unsigned)n); }
            for (int p = 0; p < passes; p++) {
                long gain = 0;
                for (int i = 0; i < nord; i++) { long cur; gain += optimise_unit(order[i], &cur); if (secs > 0 && difftime(time(NULL), t0) > secs) { gain = 0; break; } }   /* the budget also cuts a long descent short */
                if (!gain) break;
            }
            const long c = total_cost();
            fprintf(stderr, "start %d: misses %ld%s\n", start, c, c < best ? " (best)" : "");
            if (c < best) { best = c; memcpy(bofs, ofs, nu * sizeof(int)); }
            if (keep_current || difftime(time(NULL), t0) > secs * 0.6) break;
        }
        memcpy(ofs, bofs, nu * sizeof(int));
        while (!keep_current && secs > 0 && difftime(time(NULL), t0) < secs) {
            trial++;
            const int m = 2 + (int)(rnd() % 4);
            int kicked[8];
            for (int j = 0; j < m; j++) {
                const int u = order[rnd() % (unsigned)nord]; kicked[j] = u;
                const int n = (CACHE - (int)ures[u] + (int)ustep[u] - 1) / (int)ustep[u]; ofs[u] = (int)ures[u] + (int)ustep[u] * (int)(rnd() % (unsigned)n);
            }
            long cur;
            for (int j = 0; j < m; j++) optimise_unit(kicked[j], &cur);
            for (int j = 0; j < m; j++) optimise_unit(kicked[j], &cur);
            for (int i = 0; i < nord && i < 12; i++) optimise_unit(order[i], &cur);          /* the hottest units may want to follow */
            const long c = total_cost();
            if (c < best) { best = c; memcpy(bofs, ofs, nu * sizeof(int)); fprintf(stderr, "trial %d: misses %ld\n", trial, c); }
            else memcpy(ofs, bofs, nu * sizeof(int));
        }
        memcpy(ofs, bofs, nu * sizeof(int));
    }
    fprintf(stderr, "final misses %ld after %d trials\n", total_cost(), trial);
    FILE *f = fopen(argv[4], "w");
    for (int i = 0; i < nu; i++) fprintf(f, "%d %d\n", i, ofs[i]);
    fclose(f);
    char nm[4096];
    snprintf(nm, sizeof nm, "%s.stats", argv[4]); f = fopen(nm, "w");
    for (int g = 0; g < nseg; g++) {
        long tm, sm; const long m = eval_seg(&seg[g], &tm, &sm);
        fprintf(f, "%d %ld %d %ld %ld %ld %ld\n", g, seg[g].weight, seg[g].train, base_m[g], m, tm, sm);
    }
    fclose(f);
    {   /* misses per unit and who evicted whom (training segments, final layout, weights applied) */
        long *um = calloc(nu, sizeof(long)); long *pair = calloc((size_t)nu * nu, sizeof(long));
        for (int g = 0; g < nseg; g++) {
            if (!seg[g].train) continue;
            uint32_t tag[256]; unsigned mask[256]; int last[256];
            for (int s = 0; s < NSETS; s++) { tag[s] = 0xFFFFFFFFu; mask[s] = 0; last[s] = -1; }
            for (size_t t = seg[g].off; t < seg[g].off + seg[g].len; t++) {
                const int u = aev[t] >> UBITS; int s; const uint32_t l = mk_line(u, ofs[u], aev[t] & ((1u << UBITS) - 1), &s);
                const uint32_t tg = l >> 3, sb = l & 7; const long w = (long)aw[t] * seg[g].weight;
                if (tg == tag[s]) { if (!((mask[s] >> sb) & 1)) { um[u] += w; mask[s] |= 1u << sb; } }
                else { if (last[s] >= 0) pair[(size_t)u * nu + last[s]] += w; tag[s] = tg; um[u] += w; mask[s] = 1u << sb; last[s] = u; }
            }
        }
        snprintf(nm, sizeof nm, "%s.misses", argv[4]); f = fopen(nm, "w");
        for (int i = 0; i < nu; i++) if (ucnt[i]) fprintf(f, "%d %ld %ld\n", i, um[i], ucnt[i]);
        fclose(f);
        snprintf(nm, sizeof nm, "%s.pairs", argv[4]); f = fopen(nm, "w");
        for (int i = 0; i < nu; i++) for (int j = 0; j < nu; j++) if (pair[(size_t)i * nu + j]) fprintf(f, "%d %d %ld\n", i, j, pair[(size_t)i * nu + j]);
        fclose(f);
    }
    return 0;
}
