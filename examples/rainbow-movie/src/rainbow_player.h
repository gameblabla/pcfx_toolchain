/*
 * rainbow_player.h - PC-FX RAINBOW movie player: 256x448 interlaced pictures,
 * black above and below in the 480-line screen (29.97 a second) with KING ADPCM stereo sound, streamed off a
 * Mode 2 Form 2 or Mode 1 track; pictures vary in size. Movies are made by encode.py.
 *
 * Derived from the toolkit's examples/rainbow-movie player. This version
 * plays movies back to back with no pause between them:
 *
 *     Rainbow_Init(LINKED_TRACK_LBA);
 *     archive = Rainbow_Locate(0, 2324);
 *     Rainbow_Play(header_a, archive + offset_a, 0);   // cold start
 *     Rainbow_Queue(header_b, archive + offset_b);     // follows A seamlessly
 *     while (Rainbow_Service()) {
 *         if (Rainbow_Switches() != seen) ...          // B is now playing
 *     }
 *
 * Movie headers in RAM include the group checksums appended by checks.py.
 * The program carries them, so a movie costs no
 * header read. Each chunk is one disc read into the read-ahead buffer,
 * which is most of KRAM (376 Form 2 sectors), or, when that is full, into
 * 600 sectors of RAM behind it, from where the CPU moves it into KRAM as
 * room comes, also while the drive is busy retrying. Chunks go in one after another as soon as their place is free,
 * which it is once the pictures there have been on screen, and a picture
 * shows as soon as its own records are in, not only its whole chunk: a
 * drive that stalls costs the lead the buffer has built. A sequence of
 * chunk reads runs across the movies, so the next movie's first chunks are
 * read while the current one is still on screen. Its sound continues the
 * current movie's in the ADPCM rings, so picture and sound run on without a
 * break. Every movie's ADPCM ends in the decoder's reset state (the host
 * encoder lands it there), which is the state the next one starts from.
 *
 * A cold start (Rainbow_Play) keeps the last picture on screen while it seeks
 * and reads the first two chunks, unless it is asked to blank the screen.
 *
 * While a movie plays the player owns all of KRAM, the RAINBOW, both ADPCM
 * voices, the KING raster interrupt (interrupt level 13) and the CD drive.
 * A still (Rainbow_LoadStill) is read into the buffer when it is shown, or
 * ahead of time (Rainbow_WantStill).
 */
#ifndef RAINBOW_PLAYER_H
#define RAINBOW_PLAYER_H

#include <stdint.h>

typedef enum
{
    RAINBOW_OK             =  0,
    RAINBOW_ERR_NOT_FOUND  = -1,   /* no movie at the TOC / linked / nearby LBAs */
    RAINBOW_ERR_FORMAT     = -2,   /* a movie header the player cannot take */
    RAINBOW_ERR_READ       = -3,   /* a chunk could not be read (3 tries) */
    RAINBOW_ERR_STATE      = -4,   /* called out of order */
    RAINBOW_CANCELLED      =  1    /* Rainbow_PlayAt: cancelled before its movie started */
} RainbowResult;

/* Counters of the movie playing (or the last one). Read them from a RAM dump
 * through the linker map (g_rainbow_stats). */
typedef struct
{
    uint32_t state;              /*  0: 0 idle, 1 loading, 2 playing, 3 done */
    uint32_t lba;                /*  4: the current movie's first sector */
    uint32_t found_by;           /*  8: how the archive was found (DiscFoundBy) */
    uint32_t pictures;           /* 12: four-field timing slots in the current movie */
    uint32_t pictures_shown;     /* 16: the last picture shown + 1 */
    uint32_t fields;             /* 20: fields since the current movie's picture 0 */
    uint32_t held_fields;        /* 24: fields a picture was due and its data not in yet */
    uint32_t late_sound_chunks;  /* 28: chunks whose sound reached the ring after its time */
    uint32_t failed_reads;       /* 32: chunk reads that had to be retried or failed */
    uint32_t longest_read;       /* 36: the longest chunk read, in fields */
    uint32_t least_lead;         /* 40: fewest fields between a chunk's arrival and its first picture */
    uint32_t chunks;             /* 44: chunks in the current movie */
    uint32_t chunks_read;        /* 48: chunks read, all movies */
    uint32_t data_tracks;        /* 52: data tracks in the drive's TOC (0: TOC not read) */
    uint32_t movies_played;      /* 56: movies started */
    uint32_t seamless;           /* 60: movies that followed the previous one without a pause */
    uint32_t pause_fields;       /* 64: fields between movies without a new picture, all movies */
    uint32_t dropped_reads;      /* 68: reads ended early: the game stopped their movie */
    uint32_t holds;              /* 72: times a picture was held for its data */
    uint32_t copy_switches;      /* 76: reads moved to the movie track's other copy */
    uint32_t lost_chunks;        /* 80: chunks given up: picture held, silence, clock on */
} RainbowStats;

extern volatile RainbowStats g_rainbow_stats;

/* Once at start-up: KING, TETSU, KRAM, the raster interrupt, the CD bus.
 * linked_track_lba: the first sector of the data track as linked (the boot
 * program's BINARY_LBA_..._PROGRAM_BIN - 2; 0 on a data-track-first disc). */
void Rainbow_Init(uint32_t linked_track_lba);

/* Where the movie linked at `lba` is on this disc (TOC first), 0 if absent.
 * With lba 0, locate the separate movie track by TOC. Pass the authored
 * sector payload size (2048 for Mode 1 or 2324 for XA Form 2). */
uint32_t Rainbow_Locate(uint32_t lba, uint32_t bytes);

/* The movie track holds a second copy of every movie `sectors` after the
 * first (0: none). Reads the disc fails go to the other copy. */
void Rainbow_SetCopy(uint32_t sectors);

/* Stops what plays and starts `header`'s movie at `lba` once its first two
 * chunks are in. The last picture stays up meanwhile unless `blank`. */
int Rainbow_Play(const void *header, uint32_t lba, int blank);

/* Rainbow_Play with no blank that starts the movie no sooner than field
 * `not_before` (Rainbow_FieldCount); its first chunks are read meanwhile.
 * While it waits, *cancel turning nonzero (from the field interrupt, say)
 * returns RAINBOW_CANCELLED with nothing started and the picture still up. */
int Rainbow_PlayAt(const void *header, uint32_t lba, uint32_t not_before, volatile const unsigned *cancel);

/* The still picture: `sectors` sectors at `lba` (after Rainbow_Locate), its
 * even field's record `even_at` 32-bit words into the data, the odd one's
 * `odd_at`. It is read now, to check the disc, and again when it is to be
 * shown if movies have used its place since. 1 = read. */
int Rainbow_LoadStill(uint32_t lba, uint32_t sectors, uint32_t even_at, uint32_t odd_at, const uint32_t *checks);

/* The still is to be shown after the movie playing, with nothing queued:
 * once that movie is all read, the still is read too, so Rainbow_ShowStill
 * need not wait for the disc. A cold start (Rainbow_Play) cancels it. */
void Rainbow_WantStill(void);

/* Stops what plays and shows the still: it cuts in over a picture on screen
 * and fades in from black (after a fade out has ended). A movie started from
 * it (Rainbow_Play without blank) cuts in. */
void Rainbow_ShowStill(void);

/* The movie to follow the current one. Its picture 0 comes in the field
 * after the current movie's last when it is read in time; otherwise the last
 * picture is held until it is. A movie the game stops (Game_Field) drops it. */
int Rainbow_Queue(const void *header, uint32_t lba);

/* One step of the read pump; call it as often as possible.
 * 1 = a movie is playing or about to, 0 = the movie ended with nothing queued,
 * or was stopped by the game. RAINBOW_ERR_READ = paused on a failed
 * read. Call again to retry the same chunk. */
int Rainbow_Service(void);

/* While on, chunks are read in pieces, and a stop by Game_Field ends the
 * read in flight at the next piece instead of after the whole chunk. Set it
 * ahead of a moment the game may stop the movie (a cue): a whole chunk
 * takes most of a second to read. Safe from the field interrupt. */
void Rainbow_Interruptible(int on);

/* Counts the movies that started; a queued movie taking over adds one. */
uint32_t Rainbow_Switches(void);

/* Stops sound and reading. The last picture stays up unless `blank`:
 * 1 cuts to black, RAINBOW_FADE fades the picture out to black over 40
 * fields from the field interrupt (the call returns at once; the drive may
 * seek meanwhile). The VDC layer is not faded. Whichever way the screen went
 * black, the next movie fades in from it; one started over a held picture
 * cuts in. Rainbow_Play takes the same `blank` and waits for a fade out to
 * end before its movie starts. */
#define RAINBOW_FADE 2
#define RAINBOW_FADE_FIELDS 40   /* a fade's length, 0.67 s */
void Rainbow_Stop(int blank);

/* Fades out the still or held picture on screen (no movie playing), as
 * Rainbow_Stop(RAINBOW_FADE) does, but touches nothing else: safe from the
 * field interrupt while Rainbow_PlayAt reads the next movie. That movie
 * waits for the fade to end and fades in from black. */
void Rainbow_FadeStill(void);

/* Sets n palette entries from `first`, from either thread: TETSU writes
 * from the main thread must go through here while a fade may run. */
void Rainbow_Palette(unsigned first, const uint16_t *colors, unsigned n);

/* 1 while a movie fades in, -1 while the picture fades out, else 0. */
int Rainbow_Fading(void);

/* 1 while a movie has pictures left. */
int Rainbow_IsPlaying(void);

/* Fields since Rainbow_Init (the KING raster interrupt counts them, movie or
 * not), and a wait for `count` of them. */
uint32_t Rainbow_FieldCount(void);
void Rainbow_WaitFields(uint32_t count);

/* Provided by the game, both called from the field interrupt.
 * Game_Field: once a field while a movie shows, with its field number; a
 * nonzero return stops the movie (the picture stays) and drops the queue.
 * Game_Switch: when a movie starts (Rainbow_Play, or a queued movie taking
 * over), before its first Game_Field and after that field's RAINBOW
 * transfer is armed.
 * Game_Idle: once a field while no movie is playing (a still, a held last
 * picture, black, a cold start's reads), instead of Game_Field. */
extern int Game_Field(unsigned field);
/* A missing chunk holds game time. Only accept skips during the hold. */
extern int Game_Buffering(void);
extern void Game_Switch(void);
extern void Game_Idle(void);

#endif
