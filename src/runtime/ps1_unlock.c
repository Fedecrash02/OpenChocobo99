#include "ps1_unlock.h"
#include "ps1_runtime.h"
#include <stddef.h>

static bool g_enabled = false;

void ps1_unlock_enable(bool on) { g_enabled = on; }
bool ps1_unlock_enabled(void) { return g_enabled; }

uint32_t ps1_unlock_secrets(uint32_t saved) { return g_enabled ? saved | 3u : saved; }

/* One guest for each time that the story was finished, up to 8. When SELECT RACER opens
 * (func_8009B528) the game copies the number from the saved data to GUESTS. */
enum { SCREENS = 0x80068558, SCREEN_RACER = 0x0E, GUESTS = 0x800AF04F, ALL_GUESTS = 8 };

/* In the saved data. The prizes of MIRROR MODE are the 8 of the last class. */
enum { GAME_DATA_PTR = 0x8008D76C, PRIZES = 0x10, MIRROR_PRIZES = 0x0FF00000, SWITCHES = 0x1A, MIRROR_ON = 2 };

void ps1_unlock_menu(uint32_t screen) {
    const uint32_t data = ps1_mem_read32(NULL, GAME_DATA_PTR);
    if (!g_enabled && data) {
        const uint8_t switches = ps1_mem_read8(NULL, data + SWITCHES);
        if ((switches & MIRROR_ON) && (ps1_mem_read32(NULL, data + PRIZES) & MIRROR_PRIZES) != MIRROR_PRIZES)
            ps1_mem_write8(NULL, data + SWITCHES, (uint8_t)(switches & ~MIRROR_ON));
    }
    if (g_enabled && screen == ps1_mem_read32(NULL, SCREENS + SCREEN_RACER * 4u)) ps1_mem_write8(NULL, GUESTS, ALL_GUESTS);
}
