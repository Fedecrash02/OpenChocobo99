#ifndef PS1_GAME_H
#define PS1_GAME_H
/* What the game is doing, for the enhancements that depend on it. */
#include "ps1_runtime.h"
#include <stdbool.h>
#include <stddef.h>

/* Index of the function that the main loop (func_80010000) calls at every step,
 * in the table at 0x80069C1C. */
enum { GAME_STATE = 0x8007B15C, GAME_STATE_MENU = 1, GAME_STATE_STORY = 3, GAME_STATE_STORY_END = 7, GAME_STATE_PICTURE = 8, GAME_STATE_PICTURE_END = 9, GAME_STATE_RACE = 6 };

static inline uint32_t ps1_game_state(void) { return ps1_mem_read16(NULL, GAME_STATE); }

/* Title, mode, options, racer, ability, course, memory card, results of a prix. */
static inline bool ps1_game_in_menu(void) { return ps1_game_state() == GAME_STATE_MENU; }
#endif
