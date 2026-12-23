#pragma once

#include "../core/types.h"

// USB input reports of the DualShock 4 and DualSense, mapped onto the buttons
// of the PS1 digital pad (PLATFORM_PAD_* bits, set while pressed).

#define SONY_VENDOR_ID 0x054C

bool sony_hid_is_supported(u16 vendor, u16 product);

// Returns false, leaving *buttons alone, if the report is not an input report
bool sony_hid_parse(u16 product, const u8* report, u32 size, u16* buttons);
