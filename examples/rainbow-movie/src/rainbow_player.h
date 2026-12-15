/*
 * rainbow_player.h - PC-FX RAINBOW movie player: 256x480 interlaced pictures
 * (14.985 a second) with KING ADPCM stereo sound, streamed off the disc at up
 * to ~8 sectors a picture. Movies are made by tools/rainbow/rainbow_movie.py.
 *
 * High level (blocks until the movie ends; RUN skips it):
 *
 *     Rainbow_Init(LINKED_TRACK_LBA);
 *     Play_Video(BINARY_LBA_MOVIE_RMV);
 *
 * Low level (the same steps, with the program's own loop):
 *
 *     if (Rainbow_Open(lba) == RAINBOW_OK && Rainbow_Start() == RAINBOW_OK)
 *     {
 *         while (Rainbow_Service())
 *         {
 *             if (want_to_stop) break;
 *         }
 *     }
 *     Rainbow_Stop();
 *
 * Finding the movie: an LBA passed in is the one the program was LINKED with
 * (lbas.h from pcfx-cdlink). The player looks the movie up in the drive's TOC
 * first (first data track + the movie's offset into the data track as built)
 * and only falls back to that LBA, then to it moved by a 2-second gap, when
 * the TOC gives nothing. A disc whose plant moved a track still plays.
 *
 * While a movie plays the player owns: KRAM pages 0 and 1 below word 0x30001
 * of page 1, the RAINBOW, both ADPCM voices, the KING raster interrupt
 * (interrupt level 13) and the CD drive. Rainbow_Stop gives the screen back
 * black (the RAINBOW plane off); the KING raster interrupt stays installed
 * until Rainbow_Shutdown.
 *
 * Emulator-verified (pcfx-headless); this toolkit's port has not run on a
 * console. See README.md for what is and is not measured.
 */
#ifndef RAINBOW_PLAYER_H
#define RAINBOW_PLAYER_H

#include <stdint.h>

typedef enum
{
    RAINBOW_OK             =  0,
    RAINBOW_SKIPPED        =  1,   /* Play_Video: RUN was pressed */
    RAINBOW_ERR_NOT_FOUND  = -1,   /* no movie at the TOC / linked / nearby LBAs */
    RAINBOW_ERR_FORMAT     = -2,   /* a movie header the player cannot take */
    RAINBOW_ERR_READ       = -3,   /* a chunk could not be read (3 tries) */
    RAINBOW_ERR_STATE      = -4    /* called out of order */
} RainbowResult;

/* Play_Video_Options flags */
#define RAINBOW_PLAY_SKIPPABLE   0x01u   /* RUN on pad 0 ends the movie */

/* Counters of the movie playing (or the last one). Read them from a RAM dump
 * through the linker map (g_rainbow_stats), as examples/rainbow-movie's
 * `make validate` does. */
typedef struct
{
    uint32_t state;              /*  0: 0 idle, 1 open, 2 playing, 3 done */
    uint32_t lba;                /*  4: where the movie was found */
    uint32_t found_by;           /*  8: 1 TOC, 2 linked LBA, 3 searched (DiscFoundBy) */
    uint32_t pictures;           /* 12: pictures in the movie */
    uint32_t pictures_shown;     /* 16: the last picture shown + 1 */
    uint32_t fields;             /* 20: fields since picture 0 */
    uint32_t held_fields;        /* 24: fields a picture was due and its chunk not in yet */
    uint32_t late_sound_chunks;  /* 28: chunks whose sound reached the ring after its time */
    uint32_t failed_reads;       /* 32: chunk reads that had to be retried or failed */
    uint32_t longest_read;       /* 36: the longest chunk read, in fields */
    uint32_t least_lead;         /* 40: fewest fields between a chunk's arrival and its first picture */
    uint32_t chunks;             /* 44: chunks in the movie */
    uint32_t chunks_read;        /* 48: chunks read so far */
    uint32_t data_tracks;        /* 52: data tracks in the drive's TOC (0: TOC not read) */
    uint32_t movies_played;      /* 56: movies that reached their end or were stopped */
} RainbowStats;

extern volatile RainbowStats g_rainbow_stats;

/* --------------------------------------------------------------- high level */

/* Once at start-up: KING, TETSU, KRAM, the raster interrupt, the CD bus.
 * linked_track_lba: the first sector of the data track as linked (the boot
 * program's BINARY_LBA_..._PROGRAM_BIN - 2; 0 on a data-track-first disc). */
void Rainbow_Init(uint32_t linked_track_lba);

/* Plays the movie linked at `lba` from start to end; RUN skips it.
 * RAINBOW_OK, RAINBOW_SKIPPED or an error. */
int Play_Video(uint32_t lba);

/* As Play_Video, flags RAINBOW_PLAY_*. */
int Play_Video_Options(uint32_t lba, unsigned flags);

/* ---------------------------------------------------------------- low level */

/* Finds the movie (TOC first) and reads its header. */
int Rainbow_Open(uint32_t lba);

/* Reads the first two chunks, readies the sound and starts the clock: picture
 * 0 and both voices start in the same field interrupt. */
int Rainbow_Start(void);

/* One step of the read pump; call it as often as possible while the movie
 * plays (a chunk read blocks ~1 s, the pictures go on in the interrupt).
 * 1 = still playing, 0 = the movie ended or a read failed. */
int Rainbow_Service(void);

/* Stops sound and picture (the RAINBOW plane off, the screen black). */
void Rainbow_Stop(void);

/* 1 while a started movie has pictures left. */
int Rainbow_IsPlaying(void);

/* Fields since Rainbow_Init (the KING raster interrupt counts them, movie or
 * not), and a wait for `count` of them. */
uint32_t Rainbow_FieldCount(void);
void Rainbow_WaitFields(uint32_t count);

/* Removes the raster interrupt and leaves the display off. */
void Rainbow_Shutdown(void);

#endif
