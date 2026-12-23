#pragma once

#include "types.h"

// High-resolution timing
typedef struct {
    u64 start_ticks;
    u64 freq;
    f64 frame_time;
    f64 delta_time;
    u32 frame_count;
    u32 target_fps;
    bool vsync;
} Timer;

Timer* timer_create(u32 target_fps);
void timer_destroy(Timer* timer);
void timer_start_frame(Timer* timer);
void timer_end_frame(Timer* timer);
f64 timer_get_delta(Timer* timer);
f64 timer_get_time(Timer* timer);
u32 timer_get_frame_count(Timer* timer);
u32 timer_get_fps(Timer* timer);
void timer_set_target_fps(Timer* timer, u32 fps);
void timer_set_vsync(Timer* timer, bool vsync);

// Platform-specific time functions
u64 platform_get_ticks(void);
u64 platform_get_freq(void);
void platform_sleep_ms(u32 ms);
void platform_busy_wait_us(u32 us);