/*
 * main.c - RAINBOW 480i RMV2 movie example (Mode 2 Form 2, dual-copy recovery).
 *
 * Plays build/movie.rmv (from input/, or a generated test clip) in a loop with
 * a one-second black pause between passes. Press RUN to skip to the next pass.
 *
 * The player (src/rainbow_player.c, src/rainbow_disc.c) is reused from
 * Time Gal PC-FX:
 *   - RMV2 header + per-8-sector-group checksums live in RAM (movie_header.h),
 *     so there is no header seek and damaged Form 2 sectors are detected and
 *     repaired before display.
 *   - All of KRAM (except ADPCM rings, staging, and scratch) is one ring
 *     read-ahead buffer, backed by ~1.5 MB of main RAM read-ahead.
 *   - The movie sits on its own track (track 3), written twice by f2track.py
 *     so media errors switch to the second copy automatically.
 */
#include <stdint.h>
#include <pcfx/contrlr.h>

#include "lbas.h"
#include "movie_header.h"
#include "rainbow_player.h"

/* The data track's first sector as linked: two boot sectors precede the boot
 * program (pcfx-cdlink), whatever comes before the data track. */
#ifdef BINARY_LBA_RAINBOW_MOVIE_PROGRAM_BIN
#define LINKED_TRACK_LBA (BINARY_LBA_RAINBOW_MOVIE_PROGRAM_BIN - 2u)
#else
#define LINKED_TRACK_LBA 0u
#endif

/* Last result of Rainbow_Play, for the emulator gate (make validate). */
volatile int32_t g_last_play_result;

static volatile uint32_t g_prev_pad;
static volatile uint32_t g_skip_requested;

static uint32_t poll_run_pressed(void)
{
    uint32_t now = contrlr_pad_read(0);
    uint32_t pressed = now & ~g_prev_pad;
    g_prev_pad = now;
    return (pressed & JOY_RUN) ? 1u : 0u;
}

/* ------------------------------------------- callbacks required by player */

int Game_Field(unsigned field)
{
    (void)field;
    if (poll_run_pressed())
    {
        g_skip_requested = 1u;
        return 1;
    }
    return 0;
}

int Game_Buffering(void)
{
    if (poll_run_pressed())
    {
        g_skip_requested = 1u;
        return 1;
    }
    return 0;
}

void Game_Switch(void)
{
    /* Called from the field interrupt when a movie starts, after the first
     * field's RAINBOW transfer is armed. Reset per-movie UI state here. */
}

void Game_Idle(void)
{
    /* Called from the field interrupt while no movie is playing. */
    (void)poll_run_pressed();
}

int main(void)
{
    uint32_t movie_lba;

    contrlr_pad_init(0);
    Rainbow_Init(LINKED_TRACK_LBA);
    Rainbow_SetCopy(MOVIE_COPY_SECTORS);

    /* Locate the separate movie track (track 3) through the drive's TOC. */
    movie_lba = Rainbow_Locate(0u, MOVIE_SECTOR_BYTES);
    if (movie_lba == 0u)
    {
        g_last_play_result = RAINBOW_ERR_NOT_FOUND;
        for (;;)
        {
            Rainbow_WaitFields(60u);
        }
    }

    for (;;)
    {
        int rc;

        g_skip_requested = 0u;
        rc = Rainbow_Play(g_movie_header, movie_lba, 1);
        g_last_play_result = rc;

        if (rc == RAINBOW_OK)
        {
            while (Rainbow_Service() != 0)
            {
                /* Pumping chunks into KRAM + RAM read-ahead. */
            }
        }

        Rainbow_Stop(1);
        Rainbow_WaitFields(60u);      /* one second of black before looping */
    }
    return 0;
}
