#include "timing.h"
#include <stdlib.h>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    static LARGE_INTEGER g_freq = {0};
    static bool g_freq_init = false;
#elif defined(__linux__) || defined(__APPLE__)
    #include <time.h>
    #include <unistd.h>
#endif

Timer* timer_create(u32 target_fps) {
    Timer* t = (Timer*)malloc(sizeof(Timer));
    if (!t) return NULL;
    
#if defined(_WIN32)
    if (!g_freq_init) {
        QueryPerformanceFrequency(&g_freq);
        g_freq_init = true;
    }
    t->freq = g_freq.QuadPart;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    t->start_ticks = now.QuadPart;
#elif defined(__linux__) || defined(__APPLE__)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    t->freq = 1000000000ULL;  // nanoseconds
    t->start_ticks = (u64)ts.tv_sec * 1000000000ULL + (u64)ts.tv_nsec;
#endif
    
    t->frame_time = 0.0;
    t->delta_time = 1.0 / (f64)target_fps;
    t->frame_count = 0;
    t->target_fps = target_fps;
    t->vsync = true;
    
    return t;
}

void timer_destroy(Timer* timer) {
    free(timer);
}

void timer_start_frame(Timer* timer) {
    if (!timer) return;
    
#if defined(_WIN32)
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    u64 current = now.QuadPart;
#elif defined(__linux__) || defined(__APPLE__)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    u64 current = (u64)ts.tv_sec * 1000000000ULL + (u64)ts.tv_nsec;
#endif
    
    u64 elapsed = current - timer->start_ticks;
    timer->frame_time = (f64)elapsed / (f64)timer->freq;
    timer->start_ticks = current;
}

void timer_end_frame(Timer* timer) {
    if (!timer) return;
    
    timer->frame_count++;
    timer->delta_time = timer->frame_time;
    
    // Frame limiting if not using vsync
    if (!timer->vsync && timer->target_fps > 0) {
        f64 target_frame_time = 1.0 / (f64)timer->target_fps;
        if (timer->frame_time < target_frame_time) {
            f64 sleep_time = target_frame_time - timer->frame_time;
            platform_sleep_ms((u32)(sleep_time * 1000.0));
        }
    }
}

f64 timer_get_delta(Timer* timer) {
    return timer ? timer->delta_time : 0.0;
}

f64 timer_get_time(Timer* timer) {
    return timer ? timer->frame_time : 0.0;
}

u32 timer_get_frame_count(Timer* timer) {
    return timer ? timer->frame_count : 0;
}

u32 timer_get_fps(Timer* timer) {
    if (!timer || timer->delta_time <= 0.0) return 0;
    return (u32)(1.0 / timer->delta_time);
}

void timer_set_target_fps(Timer* timer, u32 fps) {
    if (timer) timer->target_fps = fps;
}

void timer_set_vsync(Timer* timer, bool vsync) {
    if (timer) timer->vsync = vsync;
}