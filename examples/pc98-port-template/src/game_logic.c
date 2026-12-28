#include "game_logic.h"

static unsigned s_frame;

void game_init(void)
{
    s_frame = 0;
}

void game_tick(const pcfx_input_state_t *input)
{
    (void)input;
    ++s_frame;
}

void game_draw(unsigned field)
{
    (void)field;
    (void)s_frame;
}
