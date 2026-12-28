/* cd_music.h - CD-DA music for the PC-FX. Copy cd_music.c and cd_music.h into a project.
 *
 * The method is the one of three games whose music plays on a real console (Rusty, Z-Fighter, FE_game):
 *   D8 seek and stay paused -> wait for its answer -> D9 play -> DD "is it the right track?"
 * No call here waits for the drive, except cd_music_init and cd_music_before_read.
 *
 *     cd_music_init();                          once, at boot
 *     cd_music_play(cd_music_first(), 1);       a request; the pump carries it out
 *     for (;;) { wait for the field; fields++; cd_music_pump(fields); ... }
 *
 *     cd_music_before_read();                   round EVERY data read: one drive, so a read stops the music
 *     eris_cd_read(...);
 *     cd_music_after_read();                    the music goes on from where it was
 *
 * Tracks are the disc's own numbers (1..99). The first music track depends on the disc's layout: ask cd_music_first().
 */
#ifndef CD_MUSIC_H
#define CD_MUSIC_H
#include <pcfx/types.h>

int  cd_music_init(void);                   /* reads the disc's TOC: 1, or 0 when the drive gave none */
int  cd_music_first(void);                  /* first audio track behind the first data track, 0 = none */
int  cd_music_last(void);                   /* last audio track of that run, 0 = none */
int  cd_music_data_track(void);             /* first data track, 0 = none */
u32  cd_music_lba(int track);               /* where a track begins (INDEX 01); last track + 1 = the lead-out; 0 = not known */

void cd_music_pump(u32 fields);             /* once per frame, with a running count of video fields (59.94 a second) */
void cd_music_play(int track, int loop);    /* asking again for the track that plays does nothing; safe every frame */
void cd_music_stop(void);
void cd_music_pause(void);
void cd_music_resume(void);                 /* from where it was paused */
void cd_music_volume(int level);            /* 0..63 */
int  cd_music_over(void);                   /* a track played with loop = 0 has come to its end */

void cd_music_before_read(void);
void cd_music_after_read(void);

enum { CD_MUSIC_IDLE, CD_MUSIC_SEEKING, CD_MUSIC_ARMED, CD_MUSIC_STARTING, CD_MUSIC_PLAYING, CD_MUSIC_OVER };
struct cd_music_debug {                     /* for tests and for a first run on a console */
    u32 state;                              /* one of the above */
    u32 seeks, plays, checks;               /* D8, D9, DD sent */
    u32 confirmed;                          /* DDs that saw the wanted track play */
    u32 refused, restarts, resets;          /* commands answered with an error, starts begun again, bus resets */
};
extern volatile struct cd_music_debug g_cd_music;
#endif
