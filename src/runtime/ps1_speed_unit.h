#ifndef PS1_SPEED_UNIT_H
#define PS1_SPEED_UNIT_H
/* "Speed Unit": the speed of the HUD in km/h. Off by default, and then nothing here has
 * effect. The game has the speed in km/h and shows 5/8 of it, with "mph" next to it. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ps1_speed_unit_enable(bool kmh);

/* Hook in func_80030294, where the HUD of a player is brought up to date: the number to show.
 * times_five: the speed in km/h, multiplied by 5; mph: that divided by 8. */
uint32_t ps1_speed_unit_shown(uint32_t times_five, uint32_t mph);

#ifdef __cplusplus
}
#endif
#endif
