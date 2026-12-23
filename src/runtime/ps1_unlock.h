#ifndef PS1_UNLOCK_H
#define PS1_UNLOCK_H
/* "Unlock All": racers, courses and MIRROR MODE. Off by default, and then nothing here
 * has effect.
 *
 * Nothing is added to the data that goes to the memory card: what the game finds there
 * is completed on the way, each time it looks. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ps1_unlock_enable(bool on);
bool ps1_unlock_enabled(void);

/* Hooks in recompiled_out.cpp: byte 0x1D of the saved data. Bit 0: Bahamut and Fantasia,
 * bit 1: Squall and the F.F.VIII Circuit. */
uint32_t ps1_unlock_secrets(uint32_t saved);

/* At each step of a menu screen: the guests, chosen by holding some buttons. With the
 * option off, MIRROR MODE goes off too unless it was earned: it would stay on, out of
 * reach. */
void ps1_unlock_menu(uint32_t screen);

#ifdef __cplusplus
}
#endif
#endif
