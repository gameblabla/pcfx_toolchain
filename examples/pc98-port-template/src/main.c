/* PC-98 -> PC-FX 7-MHz mixed-grid 480i starter.
 * Uses examples/pc98-common/ so Tetsu/KING/VDC setup is verified out of the box.
 */
#include "pcfx_mixed_480i.h"
#include "pcfx_cd_pak.h"
#include "pcfx_platform.h"
#include "game_logic.h"

/* Minimal placeholder Y8U4V4 palette (index 0 is transparent on PC-FX). */
static const u16 k_default_pal[4] = {
    0x0088u, /* 0: transparent */
    0x1888u, /* 1: dark grey    */
    0x72A7u, /* 2: slate blue   */
    0xFF88u, /* 3: white        */
};

static void fill_demo_king_bars(void)
{
    static u8 row[256];
    unsigned y, x;
    for (y = 0; y < 240u; ++y) {
        u8 idx = (u8)((y / 80u) + 1u);
        for (x = 0; x < 256u; ++x) row[x] = idx;
        pcfx_kram_write_8bpp_pixels(PCFX_480I_KING_BASE_WORD + (y * 128u), row, 256u);
        pcfx_kram_write_8bpp_pixels(PCFX_480I_KING_BASE_WORD + ((y + 256u) * 128u), row, 256u);
    }
}

int main(void)
{
    pcfx_input_state_t input;
    unsigned last_field = 2u;

    pcfx_480i_init_blank();
    pcfx_platform_set_palette(k_default_pal, 4u, 0u);

    /* Write static assets while display is blanked. */
    king_set_kram_pages(0, 0, 0, 0);
    fill_demo_king_bars();
    pcfx_480i_setup_vdc_bat(VDC0, 1);
    pcfx_480i_setup_vdc_bat(VDC1, 1);
    pcfx_480i_setup_king(PCFX_480I_KING_8BPP, PCFX_480I_KING_BASE_WORD);

    pcfx_platform_input_init(&input);
    game_init();

    pcfx_480i_set_tetsu(1, 0, 1, 0, 0);

    for (;;) {
        unsigned field = pcfx_platform_wait_field(last_field);
        pcfx_platform_input_poll(&input);
        game_tick(&input);
        pcfx_480i_select_field(field);
        game_draw(field);
        last_field = field;
    }
}
