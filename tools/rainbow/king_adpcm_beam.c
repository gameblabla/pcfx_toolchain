/*
 * adpcm.c - KING (HuC6272) 4-bit ADPCM encoder that searches ahead (host
 * tool, C99).
 *
 *     adpcm RATE_CODE [--land] [--beam N] [--commit L] [--ahead D]
 *           < mono.s16le > voice.adpcm
 *
 * Output: 16-bit little-endian words, four 4-bit codes each, the first
 * sample in bits 0..3 (the order the KING ADPCM reads KRAM). The decoder
 * model is the console's as measured (pcfxemu's soundbox.c and
 * docs/HUC6230_ADPCM_MEASURED.md): a 49-entry step table, the index moved by
 * -1 / +2 / +4 / +6 / +8, the predictor clamped to its 15-bit range; the
 * input is halved into that range.
 *
 * The toolkit's king_adpcm_enc.c picks each code greedily. Here each code
 * is chosen by a beam search over the next L + D samples instead:
 * the N cheapest decoder states (predictor, step index) are kept at every
 * sample, states that coincide are merged, and after L + D samples the first
 * L codes of the cheapest path are committed. A code that costs a little now
 * but leaves the step size where the sound goes next is found this way.
 *
 * Input is always 31468.5 Hz (525 samples a field), whatever the rate code:
 * at rate code r a code lasts 2^r output samples, over which the level goes
 * to its value in equal parts and arrives at all of it (linear interpolation
 * on; delta >> r added 2^r times, as this tool had it until 2026-12-26, loses
 * the low bits and drifts). Every one of those output samples is scored
 * against the source.
 * The input length must be a multiple of 4 << r samples.
 *
 * --land codes the last LAND_SAMPLES codes so the decoder ends with
 * predictor 0 and step index 0: its state after a reset, and the state the
 * next movie's sound is coded from, so movies played back to back decode
 * exactly as coded. A table of the states that still reach (0, 0) in the
 * codes left prunes the search; the caller fades the sound out first.
 * The final state is reported on stderr as "end PREDICTOR INDEX".
 *
 * Measured against the source (left channel, rate code 0, 7 dB clip gain),
 * signal to noise: TG_OP 30.7 dB greedy, 32.8 at beam 16, 33.1 at beam 64;
 * TG_16_01 27.5 / 29.6 / 29.9; TG_F1_01 26.4 / 28.5 / 28.8. At rate code 1
 * the greedy coder aims each code at its last output sample, half a code
 * late: 13.2 dB on TG_OP, against 23.1 searched here.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int STEP_TABLE[49] =
{
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,
      41,   45,   50,   55,   60,   66,   73,   80,   88,   97,
     107,  118,  130,  143,  157,  173,  190,  209,  230,  253,
     279,  307,  337,  371,  408,  449,  494,  544,  598,  658,
     724,  796,  876,  963, 1060, 1166, 1282, 1411, 1552
};

static const int INDEX_DELTA[16] =
{
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

#define PREDICTOR_MIN (-0x4000)
#define PREDICTOR_MAX ( 0x3FFF)

#define LAND_SAMPLES 64
#define LAND_RANGE   4096
#define LAND_INDICES 32
#define LAND_STATES  (2 * LAND_RANGE * LAND_INDICES)

static int rate_code;
static unsigned char (*reach)[LAND_STATES];

static int clamp_int(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

/* The decoder after one code: the output samples it plays into out[]. */
static void step(int *predictor, int *index, int code, int *out)
{
    const int size = STEP_TABLE[*index] * ((code & 7) + 1);
    const int from = *predictor;
    int p = from;
    int r;

    for (r = 0; r < (1 << rate_code); r++)
    {
        const int part = (size * (r + 1)) >> rate_code;

        p = clamp_int(code & 8 ? from - part : from + part, PREDICTOR_MIN, PREDICTOR_MAX);
        if (out)
        {
            out[r] = p;
        }
    }
    *predictor = p;
    *index = clamp_int(*index + INDEX_DELTA[code], 0, 48);
}

static int land_state(int predictor, int index)
{
    if (predictor < -LAND_RANGE || predictor >= LAND_RANGE || index >= LAND_INDICES)
    {
        return -1;
    }
    return (predictor + LAND_RANGE) * LAND_INDICES + index;
}

static void land_table(void)
{
    int r, s, code;

    reach = calloc(LAND_SAMPLES + 1, sizeof *reach);
    if (!reach)
    {
        exit(1);
    }
    reach[0][land_state(0, 0)] = 1;
    for (r = 1; r <= LAND_SAMPLES; r++)
    {
        for (s = 0; s < LAND_STATES; s++)
        {
            for (code = 0; code < 16; code++)
            {
                int p = s / LAND_INDICES - LAND_RANGE, i = s % LAND_INDICES, next;

                step(&p, &i, code, NULL);
                next = land_state(p, i);
                if (next >= 0 && reach[r - 1][next])
                {
                    reach[r][s] = 1;
                    break;
                }
            }
        }
    }
}

typedef struct
{
    double cost;
    int predictor;
    int index;
    int parent;
    int code;
} node;

/* An open-addressed table of the states reached at this sample. */
#define HASH_BITS 16
#define HASH_SIZE (1 << HASH_BITS)
static int hash_slot[HASH_SIZE];
static int hash_stamp[HASH_SIZE];
static int stamp;

static unsigned hash_of(int predictor, int index)
{
    return ((unsigned)(predictor * 49 + index) * 2654435761u) >> (32 - HASH_BITS);
}

/* Moves the k cheapest of a[0..m) to the front, in no order (quickselect). */
static void cheapest(node *a, int m, int k)
{
    int lo = 0, hi = m - 1;

    while (lo < hi)
    {
        const double pivot = a[(lo + hi) / 2].cost;
        int i = lo, j = hi;

        while (i <= j)
        {
            while (a[i].cost < pivot)
                i++;
            while (a[j].cost > pivot)
                j--;
            if (i <= j)
            {
                node t = a[i];
                a[i++] = a[j];
                a[j--] = t;
            }
        }
        if (k - 1 <= j)
            hi = j;
        else if (k - 1 >= i)
            lo = i;
        else
            break;
    }
}

int main(int argc, char **argv)
{
    int beam = 32, commit = 64, ahead = 64, land = 0;
    int16_t *in = NULL;
    size_t n = 0, cap = 0, got;
    int16_t buf[4096];
    int a, codes_total, spc;
    int *target;
    int predictor = 0, index = 0;
    node **level;
    int *width;
    node *cand;
    unsigned char *out_codes;
    int done = 0;

    if (argc < 2)
    {
        fprintf(stderr, "usage: %s RATE_CODE [--land] [--beam N] [--commit L] [--ahead D]\n", argv[0]);
        return 2;
    }
    rate_code = atoi(argv[1]);
    if (rate_code < 0 || rate_code > 3)
    {
        return 2;
    }
    for (a = 2; a < argc; a++)
    {
        if (!strcmp(argv[a], "--land"))
            land = 1;
        else if (!strcmp(argv[a], "--beam") && a + 1 < argc)
            beam = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--commit") && a + 1 < argc)
            commit = atoi(argv[++a]);
        else if (!strcmp(argv[a], "--ahead") && a + 1 < argc)
            ahead = atoi(argv[++a]);
        else
        {
            fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[a]);
            return 2;
        }
    }
    while ((got = fread(buf, 2, 4096, stdin)) > 0)
    {
        if (n + got > cap)
        {
            cap = cap ? cap * 2 : 1 << 20;
            in = realloc(in, cap * 2);
            if (!in)
                return 1;
        }
        memcpy(in + n, buf, got * 2);
        n += got;
    }
    spc = 1 << rate_code;
    if (n % (size_t)(4 * spc))
    {
        fprintf(stderr, "%s: %zu samples is not a multiple of %d\n", argv[0], n, 4 * spc);
        return 2;
    }
    codes_total = (int)(n / spc);
    target = malloc(n * sizeof *target);
    for (size_t i = 0; i < n; i++)
    {
        target[i] = in[i] >> 1;          /* into the decoder's 15-bit range */
    }
    if (land)
    {
        land_table();
    }

    level = malloc((commit + ahead + 1) * sizeof *level);
    width = malloc((commit + ahead + 1) * sizeof *width);
    for (a = 0; a <= commit + ahead; a++)
    {
        level[a] = malloc(beam * sizeof(node));
    }
    cand = malloc((size_t)beam * 16 * sizeof(node));
    out_codes = malloc(codes_total + 1);

    while (done < codes_total)
    {
        int window = codes_total - done < commit + ahead ? codes_total - done : commit + ahead;
        int keep, t, best, c;

        level[0][0] = (node){0.0, predictor, index, -1, 0};
        width[0] = 1;
        for (t = 0; t < window; t++)
        {
            const int pos = done + t;                 /* the code being chosen */
            const int left = codes_total - 1 - pos;   /* codes after it */
            int m = 0;

            stamp++;
            for (int b = 0; b < width[t]; b++)
            {
                const node *from = &level[t][b];

                for (c = 0; c < 16; c++)
                {
                    int p = from->predictor, i = from->index, o[8];
                    double cost = from->cost;
                    unsigned h;

                    step(&p, &i, c, o);
                    if (land && left < LAND_SAMPLES)
                    {
                        const int s = land_state(p, i);

                        if (s < 0 || !reach[left][s])
                            continue;
                    }
                    for (int r = 0; r < spc; r++)
                    {
                        const double e = target[(size_t)pos * spc + r] - o[r];
                        cost += e * e;
                    }
                    /* Merge with the same state reached another way. */
                    for (h = hash_of(p, i);; h = (h + 1) & (HASH_SIZE - 1))
                    {
                        if (hash_stamp[h] != stamp)
                        {
                            hash_stamp[h] = stamp;
                            hash_slot[h] = m;
                            cand[m++] = (node){cost, p, i, b, c};
                            break;
                        }
                        if (cand[hash_slot[h]].predictor == p && cand[hash_slot[h]].index == i)
                        {
                            if (cost < cand[hash_slot[h]].cost)
                                cand[hash_slot[h]] = (node){cost, p, i, b, c};
                            break;
                        }
                    }
                }
            }
            if (m == 0)
            {
                fprintf(stderr, "%s: no path lands at code %d\n", argv[0], pos);
                return 1;
            }
            keep = m < beam ? m : beam;
            if (m > beam)
            {
                cheapest(cand, m, beam);
            }
            memcpy(level[t + 1], cand, keep * sizeof *cand);
            width[t + 1] = keep;
        }
        /* The cheapest path; commit its first codes (all, at the end). */
        best = 0;
        for (int b = 1; b < width[window]; b++)
        {
            if (level[window][b].cost < level[window][best].cost)
                best = b;
        }
        keep = window == codes_total - done ? window : commit;
        for (t = window; t > 0; t--)
        {
            const node *x = &level[t][best];

            if (t <= keep)
                out_codes[done + t - 1] = (unsigned char)x->code;
            if (t == keep)
            {
                predictor = x->predictor;
                index = x->index;
            }
            best = x->parent;
        }
        done += keep;
    }

    for (int i = 0; i < codes_total; i += 4)
    {
        unsigned word = out_codes[i] | out_codes[i + 1] << 4 | out_codes[i + 2] << 8 | (unsigned)out_codes[i + 3] << 12;
        fputc(word & 0xFF, stdout);
        fputc(word >> 8, stdout);
    }
    fprintf(stderr, "end %d %d\n", predictor, index);
    return 0;
}
