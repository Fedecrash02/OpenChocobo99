#include "sony_hid.h"
#include "../core/platform.h"

static bool is_dualsense(u16 product) { return product == 0x0CE6 || product == 0x0DF2; }     // and Edge
static bool is_dualshock4(u16 product) { return product == 0x05C4 || product == 0x09CC; }

bool sony_hid_is_supported(u16 vendor, u16 product) {
    return vendor == SONY_VENDOR_ID && (is_dualsense(product) || is_dualshock4(product));
}

// Report 01h over USB, 64 bytes with the report number:
//   DualShock 4: sticks at 1-4, buttons at 5-6
//   DualSense:   sticks at 1-4, triggers at 5-6, counter at 7, buttons at 8-9
bool sony_hid_parse(u16 product, const u8* report, u32 size, u16* buttons) {
    // Hat switch: 0 = up, then clockwise; 8 = released
    static const u16 hat[8] = {
        PLATFORM_PAD_UP, PLATFORM_PAD_UP | PLATFORM_PAD_RIGHT, PLATFORM_PAD_RIGHT,
        PLATFORM_PAD_RIGHT | PLATFORM_PAD_DOWN, PLATFORM_PAD_DOWN, PLATFORM_PAD_DOWN | PLATFORM_PAD_LEFT,
        PLATFORM_PAD_LEFT, PLATFORM_PAD_LEFT | PLATFORM_PAD_UP
    };
    static const u16 face[4] = { PLATFORM_PAD_SQUARE, PLATFORM_PAD_CROSS, PLATFORM_PAD_CIRCLE, PLATFORM_PAD_TRIANGLE };
    static const u16 rest[6] = { PLATFORM_PAD_L1, PLATFORM_PAD_R1, PLATFORM_PAD_L2, PLATFORM_PAD_R2,
                                 PLATFORM_PAD_SELECT, PLATFORM_PAD_START };     // Share/Create, Options
    if (size != 64 || report[0] != 0x01) return false;

    const u8* b = report + (is_dualsense(product) ? 8 : 5);
    u16 out = 0;
    if ((b[0] & 15) < 8) out |= hat[b[0] & 15];
    for (int i = 0; i < 4; i++) if (b[0] & (0x10 << i)) out |= face[i];
    for (int i = 0; i < 6; i++) if (b[1] & (1 << i)) out |= rest[i];

    // Left stick past half of its travel, unless the D-pad is in use
    if ((b[0] & 15) >= 8) {
        if (report[1] < 0x40) out |= PLATFORM_PAD_LEFT;
        if (report[1] > 0xC0) out |= PLATFORM_PAD_RIGHT;
        if (report[2] < 0x40) out |= PLATFORM_PAD_UP;
        if (report[2] > 0xC0) out |= PLATFORM_PAD_DOWN;
    }
    *buttons = out;
    return true;
}
