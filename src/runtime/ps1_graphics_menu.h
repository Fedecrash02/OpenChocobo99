#ifndef PS1_GRAPHICS_MENU_H
#define PS1_GRAPHICS_MENU_H
/* "Graphics Set-up": the entries in the OPTIONS screen of the game and in the pause
 * of a race, and the screen that they open. Text, cursor, panels, sounds and input are those of the game. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hook in func_8003BE50, which runs the menu screens: called instead of the function
 * of the current screen. Returns false if the game has to run it as usual. */
bool ps1_graphics_menu(uint8_t *rdram, void *ctx, uint32_t screen);

/* The same screen from the pause of a race, with the settings of the picture only.
 * Hook in func_80030784, which opens a menu: the pause gets one more row.
 * Hook in func_80030A6C, the main loop of a race: runs the pause, with the registers of
 * func_800308C0 and in its place.
 * Hook in func_80030294: the screen, once per image. */
uint32_t ps1_pause_menu_pages(uint32_t menu, uint32_t caller);
void ps1_pause_menu_step(uint8_t *rdram, void *ctx);
void ps1_pause_menu_draw(uint8_t *rdram, void *ctx);

/* For other screens of the port: the functions of the game, by address, and its texts. */
void     ps1_menu_begin(uint8_t *rdram, void *ctx);     /* before the others, at every step */
uint32_t ps1_menu_call(uint32_t fn, int count, const uint32_t *arguments);
uint32_t ps1_menu_text(const char *ascii);              /* in the characters of the game; until the next step */
uint32_t ps1_menu_color(const char *digits);            /* red, green, blue: 0-9, 8 is neutral */

#ifdef __cplusplus
}
#endif
#endif
