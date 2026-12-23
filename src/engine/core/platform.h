#pragma once

#include "types.h"

// Platform abstraction layer

// Window management
bool platform_create_window(const char* title, u32 width, u32 height, bool fullscreen);
bool platform_pump_events(void);
void platform_swap_buffers(void);
void platform_destroy_window(void);
bool platform_window_running(void);
void* platform_get_window_handle(void);
// Borderless window on the whole monitor, or back to the previous one
void platform_set_fullscreen(bool on);

// Digital pads in ports 0 and 1. The keyboard always drives the first; USB pads
// add to it or fill the second. Bits are set while pressed, in the order of the
// PS1 pad packet. Buttons tapped since the last call are included, so a press
// shorter than one frame is not lost.
enum {
    PLATFORM_PAD_SELECT = 0x0001, PLATFORM_PAD_START    = 0x0008,
    PLATFORM_PAD_UP     = 0x0010, PLATFORM_PAD_RIGHT    = 0x0020,
    PLATFORM_PAD_DOWN   = 0x0040, PLATFORM_PAD_LEFT     = 0x0080,
    PLATFORM_PAD_L2     = 0x0100, PLATFORM_PAD_R2       = 0x0200,
    PLATFORM_PAD_L1     = 0x0400, PLATFORM_PAD_R1       = 0x0800,
    PLATFORM_PAD_TRIANGLE = 0x1000, PLATFORM_PAD_CIRCLE = 0x2000,
    PLATFORM_PAD_CROSS  = 0x4000, PLATFORM_PAD_SQUARE   = 0x8000
};
bool platform_pad_connected(u32 port);
u16 platform_pad_buttons(u32 port);
// With --analog, a USB pad is also an analog one: right x, y, left x, y, 80h at rest.
// False for the keyboard alone and without the option: the pad is digital.
void platform_pad_use_sticks(bool on);
bool platform_pad_sticks(u32 port, u8 sticks[4]);

// Audio output, 44100 Hz stereo. Writing never blocks.
#define PLATFORM_AUDIO_TARGET 2940              // frames to keep queued (about 67 ms)
s32 platform_audio_queued(void);                // frames not played yet, -1 without a device
void platform_audio_write(const s16* frames, u32 count);

// Timing
u64 platform_get_ticks(void);
u64 platform_get_freq(void);
void platform_sleep_ms(u32 ms);
void platform_busy_wait_us(u32 us);
