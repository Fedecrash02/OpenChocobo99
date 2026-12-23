#include "pad.h"
#include "../core/core.h"
#include <string.h>

static PadState g_pads[2] = {0};

CrResult pad_init(void) {
    memset(g_pads, 0, sizeof(g_pads));
    CR_LOG(CR_LOG_INFO, "Pad initialized");
    return CR_OK;
}

void pad_shutdown(void) {
    (void)g_pads;
}

void pad_update(void) {
    // Poll input from platform (Win32, SDL2, etc.)
    // For now, all pads remain at default state
}

PadState* pad_get_state(u8 port, u8 slot) {
    if (port >= 2) return NULL;
    return &g_pads[port];
}

bool pad_button_pressed(PadState* pad, u16 button) {
    if (!pad) return false;
    return (pad->buttons & button) != 0;
}