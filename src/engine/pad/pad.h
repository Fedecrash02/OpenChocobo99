#pragma once

#include "../core/types.h"

// PS1 controller input emulation

typedef struct {
    u16 buttons;      // Button bitmask
    s8  lx, ly;       // Left analog stick (-128 to 127)
    s8  rx, ry;       // Right analog stick
    u8  l2, r2;       // Pressure-sensitive buttons
} PadState;

#define PAD_BUTTON_SELECT  0x0001
#define PAD_BUTTON_L3      0x0002
#define PAD_BUTTON_R3      0x0004
#define PAD_BUTTON_START   0x0008
#define PAD_BUTTON_UP      0x0010
#define PAD_BUTTON_RIGHT   0x0020
#define PAD_BUTTON_DOWN    0x0040
#define PAD_BUTTON_LEFT    0x0080
#define PAD_BUTTON_L2      0x0100
#define PAD_BUTTON_R2      0x0200
#define PAD_BUTTON_L1      0x0400
#define PAD_BUTTON_R1      0x0800
#define PAD_BUTTON_TRIANGLE 0x1000
#define PAD_BUTTON_CIRCLE   0x2000
#define PAD_BUTTON_CROSS    0x4000
#define PAD_BUTTON_SQUARE   0x8000

CrResult pad_init(void);
void pad_shutdown(void);
void pad_update(void);
PadState* pad_get_state(u8 port, u8 slot);
bool pad_button_pressed(PadState* pad, u16 button);