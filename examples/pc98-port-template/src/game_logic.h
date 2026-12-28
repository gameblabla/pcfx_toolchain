#ifndef GAME_LOGIC_H
#define GAME_LOGIC_H

#include "pcfx_platform.h"

void game_init(void);
void game_tick(const pcfx_input_state_t *input);
void game_draw(unsigned field);

#endif /* GAME_LOGIC_H */
