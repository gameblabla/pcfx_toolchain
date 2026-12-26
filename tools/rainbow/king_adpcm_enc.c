/*
 * king_adpcm_enc.c - KING (HuC6272) 4-bit ADPCM encoder, host tool (C99).
 *
 *     king-adpcm-enc RATE_CODE [--normalize] < mono.s16le > voice.adpcm
 *
 * Input:  mono signed 16-bit little-endian PCM at the rate the KING plays
 *         RATE_CODE at (0 = 31468.5 Hz, the master clock / 682.5, exactly
 *         525 samples a field; 1 = half that; 2 = a quarter; 3 = an eighth).
 * Output: 16-bit little-endian words, four 4-bit codes each, the first
 *         sample in bits 0..3 (the order the KING ADPCM reads KRAM).
 *
 * The coding model is the decoder as measured on a console (pcfxemu's
 * docs/HUC6230_ADPCM_MEASURED.md): a 49-entry step table, the index moved
 * by -1 / +2 / +4 / +6 / +8, the predictor clamped to the decoder's 15-bit
 * range. The level arrives at all of a code's change at every rate code.
 * (Until 2026-12-26 this tool, like older emulators and FE_game's
 * pcfx/tools/adpcm_enc.c, added delta >> RATE_CODE 2^RATE_CODE times: at
 * rate codes 1..3 that loses the low bits, and what a console plays drifted
 * away from what was meant. Rate code 0 is as it was.) For every sample the
 * encoder tries all 16 codes and keeps the one whose decoded value lands
 * closest to the target (a greedy closed-loop search: the decoder state it
 * tracks is exactly the hardware's, so the streams never drift apart).
 *
 * The level is kept (the signal is only halved into the decoder's 15-bit
 * range): a movie's sound must match its source. --normalize raises a quiet
 * clip towards 0x3000 (at most 4x), as the sound-effect converters do.
 *
 * The output is padded with silence to a whole word (four samples).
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

static int clamp_int(int value, int low, int high)
{
    if (value < low)
    {
        return low;
    }
    if (value > high)
    {
        return high;
    }
    return value;
}

/* Read all of stdin as 16-bit samples. Returns the sample count. */
static size_t read_samples(int16_t **out_samples)
{
    size_t capacity = 1u << 20;
    size_t count = 0;
    int16_t *samples = (int16_t *)malloc(capacity * sizeof *samples);
    int16_t buffer[4096];
    size_t got;

    if (samples == NULL)
    {
        return 0;
    }

    while ((got = fread(buffer, sizeof buffer[0], 4096, stdin)) > 0)
    {
        if (count + got > capacity)
        {
            int16_t *grown;

            capacity *= 2;
            grown = (int16_t *)realloc(samples, capacity * sizeof *samples);
            if (grown == NULL)
            {
                free(samples);
                return 0;
            }
            samples = grown;
        }
        memcpy(samples + count, buffer, got * sizeof buffer[0]);
        count += got;
    }

    *out_samples = samples;
    return count;
}

int main(int argc, char **argv)
{
    int rate_code;
    int normalize = 0;
    int16_t *samples = NULL;
    size_t sample_count;
    size_t total;
    size_t i;
    double gain = 1.0;
    int predictor = 0;
    int step_index = 0;
    unsigned word = 0;

    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "usage: %s RATE_CODE(0..3) [--normalize] < mono.s16le > out.adpcm\n", argv[0]);
        return 2;
    }

    rate_code = atoi(argv[1]);
    if (rate_code < 0 || rate_code > 3)
    {
        fprintf(stderr, "%s: RATE_CODE must be 0..3\n", argv[0]);
        return 2;
    }
    if (argc == 3)
    {
        if (strcmp(argv[2], "--normalize") != 0)
        {
            fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[2]);
            return 2;
        }
        normalize = 1;
    }

    sample_count = read_samples(&samples);
    if (samples == NULL)
    {
        fprintf(stderr, "%s: out of memory\n", argv[0]);
        return 1;
    }

    /* Into the decoder's 15-bit range. */
    for (i = 0; i < sample_count; i++)
    {
        samples[i] = (int16_t)(samples[i] >> 1);
    }

    if (normalize)
    {
        int peak = 1;

        for (i = 0; i < sample_count; i++)
        {
            int magnitude = abs(samples[i]);

            if (magnitude > peak)
            {
                peak = magnitude;
            }
        }
        gain = 0x3000 / (double)peak;
        if (gain > 4.0)
        {
            gain = 4.0;
        }
    }

    total = (sample_count + 3u) & ~(size_t)3u;
    for (i = 0; i < total; i++)
    {
        int target = 0;
        long best_error = -1;
        int best_code = 0;
        int best_predictor = predictor;
        int best_index = step_index;
        int code;

        if (i < sample_count)
        {
            target = clamp_int((int)(samples[i] * gain), PREDICTOR_MIN, PREDICTOR_MAX);
        }

        for (code = 0; code < 16; code++)
        {
            /* At rate codes 1..3 the decoder gets there in 2, 4 or 8 parts,
               which add up to the whole. */
            int delta = STEP_TABLE[step_index] * ((code & 7) + 1);
            int candidate;
            long error;

            if (code & 8)
            {
                delta = -delta;
            }
            candidate = clamp_int(predictor + delta, PREDICTOR_MIN, PREDICTOR_MAX);

            error = (long)(target - candidate) * (long)(target - candidate);
            if (best_error < 0 || error < best_error)
            {
                best_error = error;
                best_code = code;
                best_predictor = candidate;
                best_index = clamp_int(step_index + INDEX_DELTA[code], 0, 48);
            }
        }

        predictor = best_predictor;
        step_index = best_index;
        word |= (unsigned)best_code << (4 * (int)(i & 3u));

        if ((i & 3u) == 3u)
        {
            fputc((int)(word & 0xFFu), stdout);
            fputc((int)(word >> 8), stdout);
            word = 0;
        }
    }

    free(samples);
    return 0;
}
