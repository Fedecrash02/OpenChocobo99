#pragma once

#include "../core/types.h"

// Input reports of the DualShock 4 and DualSense, by USB or Bluetooth, mapped onto the
// buttons of the PS1 digital pad (PLATFORM_PAD_* bits, set while pressed).

#define SONY_VENDOR_ID 0x054C

bool sony_hid_is_supported(u16 vendor, u16 product);

// Returns false, leaving the rest alone, if the report is not an input report.
// sticks: left x, y, right x, y
bool sony_hid_parse(u16 product, const u8* report, u32 size, u16* buttons, u8 sticks[4]);

// Shared by all pads: directions of a hat switch (0 = up, then clockwise; 8 or more =
// released), or of a left stick past half of its travel
u16 pad_hat_buttons(u32 hat);
u16 pad_stick_buttons(u8 x, u8 y);
