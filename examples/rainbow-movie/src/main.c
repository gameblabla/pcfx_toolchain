/*
 * main.c - RAINBOW movie example: plays the movie made from input/ (or the
 * generated test clip), then plays it again after a second of black, for ever.
 * RUN skips to the next pass.
 *
 * The movie's LBA comes from lbas.h, which pcfx-cdlink writes. That is the
 * LBA the program was linked with; Play_Video looks the movie up in the
 * drive's TOC first and only falls back to it (rainbow_player.h).
 */
#include <stdint.h>

#include "lbas.h"
#include "rainbow_player.h"

/* The movie, appended to the disc as build/movie.rmv (Makefile APPEND). */
#ifndef BINARY_LBA_MOVIE_RMV
#define BINARY_LBA_MOVIE_RMV 0u          /* first link, before cdlink has run */
#endif

/* The data track's first sector as linked: two boot sectors in front of the
 * boot program (pcfx-cdlink), whatever comes before the track. */
#ifdef BINARY_LBA_RAINBOW_MOVIE_PROGRAM_BIN
#define LINKED_TRACK_LBA (BINARY_LBA_RAINBOW_MOVIE_PROGRAM_BIN - 2u)
#else
#define LINKED_TRACK_LBA 0u
#endif

/* Last result of Play_Video, for the emulator gate (make validate). */
volatile int32_t g_last_play_result;

int main(void)
{
    Rainbow_Init(LINKED_TRACK_LBA);

    for (;;)
    {
        g_last_play_result = Play_Video(BINARY_LBA_MOVIE_RMV);
        Rainbow_WaitFields(60);         /* a second of black */
    }
    return 0;
}
