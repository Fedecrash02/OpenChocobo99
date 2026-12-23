#ifndef PS1_GRAPHICS_MENU_H
#define PS1_GRAPHICS_MENU_H
/* "Graphics Set-up": the entry in the OPTIONS screen of the game and the screen
 * that it opens. Text, cursor, panels, sounds and input are those of the game. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hook in func_8003BE50, which runs the menu screens: called instead of the function
 * of the current screen. Returns false if the game has to run it as usual. */
bool ps1_graphics_menu(uint8_t *rdram, void *ctx, uint32_t screen);

#ifdef __cplusplus
}
#endif
#endif
