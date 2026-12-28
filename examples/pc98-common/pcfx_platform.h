#ifndef PCFX_PLATFORM_H
#define PCFX_PLATFORM_H

/* Portable PC-98 -> PC-FX platform seam.
 *
 * Keep ported game logic (src/game_logic.c) calling only these thin inline/stub
 * interfaces so PC-98 DOS/BIOS/GDC/OPNA assumptions never leak into PC-FX code.
 */

#include <pcfx/types.h>
#include <pcfx/tetsu.h>
#include <pcfx/contrlr.h>
#include "pcfx_mixed_480i.h"

typedef struct pcfx_input_state {
    u32 held;
    u32 pressed;
    u32 prev;
} pcfx_input_state_t;

static inline void pcfx_platform_input_init(pcfx_input_state_t *in)
{
    in->held = 0;
    in->pressed = 0;
    in->prev = 0;
    contrlr_pad_init(0);
}

static inline void pcfx_platform_input_poll(pcfx_input_state_t *in)
{
    u32 cur = (u32)contrlr_pad_read(0);
    in->prev = in->held;
    in->held = cur;
    in->pressed = cur & ~in->prev;
}

/* Write a Y8U4V4 palette safely (call during vblank / while display is blanked). */
static inline void pcfx_platform_set_palette(const u16 *y8u4v4, unsigned count, unsigned base_idx)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        tetsu_set_palette((u16)(base_idx + i), y8u4v4[i]);
    }
}

/* Block until the next field transition inside vertical blank (raster < 17). */
static inline unsigned pcfx_platform_wait_field(unsigned last_field)
{
    for (;;) {
        unsigned field = (unsigned)tetsu_get_field();
        unsigned raster = pcfx_stable_raster();
        if (field != last_field && raster < 17u) {
            return field;
        }
    }
}

/* Semantic audio & optional RAINBOW video slot hooks.
 * Override or implement in your game's platform_audio.c / platform_video.c.
 */
static inline void pcfx_audio_play_bgm(unsigned track_id) { (void)track_id; }
static inline void pcfx_audio_stop_bgm(void) {}
static inline void pcfx_audio_play_sfx(unsigned sfx_id)   { (void)sfx_id; }
static inline int  pcfx_video_play_slot(u32 slot_lba)     { (void)slot_lba; return 0; }

#endif /* PCFX_PLATFORM_H */
