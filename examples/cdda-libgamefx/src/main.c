/* CD-DA player: the smallest program that plays the disc's music tracks the way that works on a console (cd_music.c).
 * The square goes on moving through every seek: the music never stops the game. */
#include <pcfx/types.h>
#include <pcfx/contrlr.h>
#include <eris/cd.h>

#include "screen.h"
#include <eris/cdda.h>

volatile u32 g_fields;                              /* counts every field when nothing holds the program up (README: test) */
volatile u32 g_reads;                               /* data reads that worked */

static u8 g_buffer[32 * 2048] __attribute__((aligned(4)));

/* A data read is allowed only between these two calls. */
static void read_something(void)
{
    eris_cdda_before_read();
    if (eris_cd_read(eris_cdda_track_lba(eris_cdda_data_track()), g_buffer, sizeof g_buffer)) g_reads++;
    eris_cdda_notify_cd_read();
}

static void draw_track(int track)
{
    char text[] = "TRACK 00";
    text[6] = (char)('0' + track / 10);
    text[7] = (char)('0' + track % 10);
    game_screen_text(GAME_PAGE0, 24, 52, text, 4);
}

int main(void)
{
    static const char *const STATE[] = { "STOPPED ", "SEEKING ", "ARMED   ", "STARTING", "PLAYING ", "OVER    " };
    u32 previous = 0, shown = ~0u;
    int track, volume = 48, paused = 0;
    unsigned x = 0;

    game_screen_init();
    game_screen_text(GAME_PAGE0, 24, 20, "CD-DA PLAYER", 2);
    contrlr_pad_init(0);

    if (!eris_cdda_music_init() || !eris_cdda_first_track()) {
        game_screen_text(GAME_PAGE0, 24, 52, "NO MUSIC TRACKS", 6);
        for (;;) { }
    }
    game_screen_text(GAME_PAGE0, 24, 116, "LEFT/RIGHT  TRACK", 2);
    game_screen_text(GAME_PAGE0, 24, 132, "UP/DOWN     VOLUME", 2);
    game_screen_text(GAME_PAGE0, 24, 148, "I           PAUSE", 2);
    game_screen_text(GAME_PAGE0, 24, 164, "II          READ THE DISC", 2);

    track = eris_cdda_first_track();
    draw_track(track);
    eris_cdda_music_set_volume(volume);
    eris_cdda_music_play(track, 1);                        /* loop */

    for (;;) {
        u32 pad, pressed;
        game_screen_wait_frame();
        g_fields++;
        eris_cdda_music_pump_fields(g_fields);                    /* once a frame, always: title, menus, game */

        pad = contrlr_pad_read(0);
        pressed = pad & ~previous;
        previous = pad;
        if (pressed & (JOY_LEFT | JOY_RIGHT)) {
            track += pressed & JOY_RIGHT ? 1 : -1;
            if (track > eris_cdda_last_track()) track = eris_cdda_first_track();
            if (track < eris_cdda_first_track()) track = eris_cdda_last_track();
            paused = 0;
            eris_cdda_music_play(track, 1);
            draw_track(track);
        }
        if (pressed & JOY_UP) eris_cdda_music_set_volume(volume += volume < 63 ? 3 : 0);
        if (pressed & JOY_DOWN) eris_cdda_music_set_volume(volume -= volume > 0 ? 3 : 0);
        if (pressed & JOY_I) {
            paused = !paused;
            if (paused) eris_cdda_music_pause(); else eris_cdda_music_resume();
        }
        if (pressed & JOY_II) read_something();

        if (eris_cdda_music_debug()->state != shown) {
            shown = eris_cdda_music_debug()->state;
            game_screen_text(GAME_PAGE0, 24, 68, STATE[shown], 7);
        }
        game_screen_rect(GAME_PAGE0, 24 + x, 96, 8, 8, 1);
        x = (x + 2) % 192;
        game_screen_rect(GAME_PAGE0, 24 + x, 96, 8, 8, 5);
    }
}
