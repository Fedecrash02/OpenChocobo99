#include "sony_hid.h"
#include "../core/platform.h"
#include <string.h>

static bool is_dualsense(u16 product) { return product == 0x0CE6 || product == 0x0DF2; }     // and Edge
static bool is_dualshock4(u16 product) { return product == 0x05C4 || product == 0x09CC || product == 0x0BA0; }      // and its adapter

bool sony_hid_is_supported(u16 vendor, u16 product) {
    return vendor == SONY_VENDOR_ID && (is_dualsense(product) || is_dualshock4(product));
}

u16 pad_hat_buttons(u32 hat) {
    static const u16 k_hat[8] = {
        PLATFORM_PAD_UP, PLATFORM_PAD_UP | PLATFORM_PAD_RIGHT, PLATFORM_PAD_RIGHT,
        PLATFORM_PAD_RIGHT | PLATFORM_PAD_DOWN, PLATFORM_PAD_DOWN, PLATFORM_PAD_DOWN | PLATFORM_PAD_LEFT,
        PLATFORM_PAD_LEFT, PLATFORM_PAD_LEFT | PLATFORM_PAD_UP
    };
    return hat < 8 ? k_hat[hat] : 0;
}

u16 pad_stick_buttons(u8 x, u8 y) {
    u16 out = 0;
    if (x < 0x40) out |= PLATFORM_PAD_LEFT;
    if (x > 0xC0) out |= PLATFORM_PAD_RIGHT;
    if (y < 0x40) out |= PLATFORM_PAD_UP;
    if (y > 0xC0) out |= PLATFORM_PAD_DOWN;
    return out;
}

// Where the sticks (4 bytes) and the buttons (2 bytes) are in each report:
//   01h by USB, 64 bytes:       DualShock 4 at 1 and 5, DualSense at 1 and 8
//   01h by Bluetooth, shorter:  both at 1 and 5
//   11h by Bluetooth:           DualShock 4 at 3 and 7, once a program has asked for it
//   31h by Bluetooth:           DualSense at 2 and 9, the same
// Windows gives Bluetooth reports the size of the longest one, never 64.
bool sony_hid_parse(u16 product, const u8* report, u32 size, u16* buttons, u8 sticks[4]) {
    static const u16 face[4] = { PLATFORM_PAD_SQUARE, PLATFORM_PAD_CROSS, PLATFORM_PAD_CIRCLE, PLATFORM_PAD_TRIANGLE };
    static const u16 rest[6] = { PLATFORM_PAD_L1, PLATFORM_PAD_R1, PLATFORM_PAD_L2, PLATFORM_PAD_R2,
                                 PLATFORM_PAD_SELECT, PLATFORM_PAD_START };     // Share/Create, Options
    if (size < 10) return false;
    u32 s, b;
    if (report[0] == 0x01) { s = 1; b = is_dualsense(product) && size == 64 ? 8 : 5; }
    else if (report[0] == 0x11 && is_dualshock4(product)) { s = 3; b = 7; }
    else if (report[0] == 0x31 && is_dualsense(product)) { s = 2; b = 9; }
    else return false;
    if (b + 2 > size) return false;

    const u32 hat = report[b] & 15;
    u16 out = pad_hat_buttons(hat);
    for (int i = 0; i < 4; i++) if (report[b] & (0x10 << i)) out |= face[i];
    for (int i = 0; i < 6; i++) if (report[b + 1] & (1 << i)) out |= rest[i];
    if (hat >= 8) out |= pad_stick_buttons(report[s], report[s + 1]);       // unless the D-pad is in use
    *buttons = out;
    memcpy(sticks, report + s, 4);
    return true;
}
