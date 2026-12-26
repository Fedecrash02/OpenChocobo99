#include "frame_pacer.h"
#include "../core/platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool g_display_known = false;

void frame_pacer_display_changed(void) { g_display_known = false; }

// ------------------------------------------------------------------ statistics

#define STAT_BINS 10000                         // 0.01 ms each, the last one is open
#define STAT_REPORT_FRAMES 1800u

typedef struct { u32 bin[STAT_BINS]; u32 count, over16, over33; double sum, max; } FrameStats;
static bool g_stats = false;
static FrameStats g_frame, g_work, g_opengl, g_frame_all, g_work_all, g_opengl_all;

static void stat_add(FrameStats* s, double ms) {
    const u32 b = ms < STAT_BINS / 100.0 ? (u32)(ms * 100.0) : STAT_BINS - 1u;
    s->bin[b]++;
    s->count++;
    s->sum += ms;
    if (ms > s->max) s->max = ms;
    if (ms > 16.67 + 1.0) s->over16++;          // 1 ms of tolerance: 16.67 is the target
    if (ms > 33.33) s->over33++;
}

static double stat_percentile(const FrameStats* s, double p) {
    u32 left = (u32)(s->count * p);
    for (u32 b = 0; b < STAT_BINS; b++) {
        if (s->bin[b] > left) return (b + 0.5) / 100.0;
        left -= s->bin[b];
    }
    return s->max;
}

static void stat_print(const char* what, const FrameStats* s) {
    if (!s->count) return;
    printf("[PACER] %s: frames=%u mean=%.2f p95=%.2f p99=%.2f max=%.2f ms, >17.67ms: %u, >33.33ms: %u\n",
           what, s->count, s->sum / s->count, stat_percentile(s, 0.95), stat_percentile(s, 0.99),
           s->max, s->over16, s->over33);
}

static void stat_report_total(void) {
    stat_print("total frame", &g_frame_all);
    stat_print("total work ", &g_work_all);
    stat_print("total OpenGL", &g_opengl_all);
}

void frame_pacer_enable_stats(void) {
    if (!g_stats) atexit(stat_report_total);
    g_stats = true;
}

static void stat_frame(double frame_ms, double work_ms, double opengl_ms) {
    // Work also counts what Windows does before it gives control back, as while the window is resized
    if (frame_ms > 100.0) printf("[PACER] slow frame: %.0f ms (work %.0f, OpenGL %.0f, buffer swap %.0f)\n",
                                 frame_ms, work_ms, opengl_ms, frame_ms - work_ms - opengl_ms);
    stat_add(&g_frame, frame_ms);
    stat_add(&g_work, work_ms);
    stat_add(&g_opengl, opengl_ms);
    stat_add(&g_frame_all, frame_ms);
    stat_add(&g_work_all, work_ms);
    stat_add(&g_opengl_all, opengl_ms);
    if (g_frame.count < STAT_REPORT_FRAMES) return;
    stat_print("frame", &g_frame);
    stat_print("work ", &g_work);
    stat_print("OpenGL", &g_opengl);
    memset(&g_frame, 0, sizeof(g_frame));
    memset(&g_work, 0, sizeof(g_work));
    memset(&g_opengl, 0, sizeof(g_opengl));
}

static u64 g_driver_since, g_driver_ticks;      // in OpenGL since the last frame
static u32 g_driver_depth;

void frame_pacer_driver(bool busy) {
    if (busy) {
        if (g_driver_depth++ == 0) g_driver_since = platform_get_ticks();
    } else if (g_driver_depth && --g_driver_depth == 0) {
        g_driver_ticks += platform_get_ticks() - g_driver_since;
    }
}

static struct { u32 images, frames; double ms, work, fps, work_ms; } g_rate;

void frame_pacer_new_image(void) { g_rate.images++; }

void frame_pacer_rate(double* fps, double* work_ms) {
    *fps = g_rate.fps;
    *work_ms = g_rate.work_ms;
}

static void rate_frame(double frame_ms, double work_ms) {
    g_rate.frames++;
    g_rate.ms += frame_ms;
    g_rate.work += work_ms;
    if (g_rate.ms < 500.0) return;
    g_rate.fps = g_rate.images * 1000.0 / g_rate.ms;
    g_rate.work_ms = g_rate.work / g_rate.frames;
    g_rate.images = g_rate.frames = 0;
    g_rate.ms = g_rate.work = 0.0;
}

// --------------------------------------------------------------------- pacing

static PacerVsync g_vsync = PACER_VSYNC_AUTO;

void frame_pacer_set_vsync(PacerVsync mode) {
    if (mode != g_vsync) g_display_known = false;
    g_vsync = mode;
}

// Refreshes per frame when the display can set the pace, 0 when it cannot.
static u32 choose_swap_interval(HWND hwnd, double fps, double* locked_fps) {
    typedef BOOL (WINAPI * SwapIntervalProc)(int);
    const SwapIntervalProc swap_interval = (SwapIntervalProc)(void*)wglGetProcAddress("wglSwapIntervalEXT");
    MONITORINFOEXA mi = { .cbSize = sizeof(mi) };
    DEVMODEA dm = { .dmSize = sizeof(dm) };
    double hz = 0.0;
    if (GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi) &&
        EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        hz = dm.dmDisplayFrequency;
    const u32 n = (u32)(hz / fps + 0.5);
    const bool locked = g_vsync != PACER_VSYNC_OFF && swap_interval && n && fabs(hz / n / fps - 1.0) < 0.015;
    if (swap_interval) swap_interval(locked ? (int)n : g_vsync == PACER_VSYNC_ON);
    // 59.94 Hz is reported as 59: the timer must never be slower than the display
    if (locked) *locked_fps = fmax(hz / n, ceil(fps));
    printf("[PACER] display %.0f Hz, game %.2f fps: paced by %s\n", hz, fps,
           locked ? "vertical sync" : g_vsync == PACER_VSYNC_ON ? "timer, shown at the next refresh" : "timer");
    return locked ? n : 0;
}

static void wait_until(u64 deadline, u64 freq) {
    for (;;) {
        const u64 now = platform_get_ticks();
        if (now >= deadline) return;
        const u32 ms = (u32)((deadline - now) * 1000u / freq);
        if (ms > 1u) platform_sleep_ms(ms - 1u);    // may last up to 1 ms more
        else YieldProcessor();
    }
}

static u64 g_last, g_period;                    // when the last frame was shown, and how long it should last

bool frame_pacer_due(void) { return g_last && platform_get_ticks() - g_last > g_period * 8u / 10u; }

// With vertical sync a frame that misses its refresh delays all that follow: on a slow
// computer the race would be in slow motion, and the music with holes. For each refresh lost
// one frame is not shown, never two in a row. Longer stops are not made up for.
#define LATE_MOST 4u
static u32 g_owed;
static u32 g_behind;                            // frames to go before the last delay is forgotten
static bool g_skipped;

bool frame_pacer_behind(void) { return g_behind != 0; }

static bool skip_frame(void) {
    if (!g_owed || g_skipped) return false;
    g_owed--;
    return g_skipped = true;
}

static void count_late(u64 elapsed) {
    const u32 lasted = (u32)((elapsed + g_period / 2u) / g_period), due = g_skipped ? 2u : 1u;
    g_skipped = false;
    if (lasted > due && lasted <= due + LATE_MOST) g_behind = LATE_MOST;
    if (lasted > due + LATE_MOST) g_owed = 0;
    else if (lasted > due) g_owed = g_owed + lasted - due < LATE_MOST ? g_owed + lasted - due : LATE_MOST;
}

void frame_pacer_present(HWND hwnd, HDC hdc, double fps) {
    static HMONITOR monitor = NULL;
    static double known_fps = 0.0, locked_fps = 0.0;
    static u32 interval = 0;
    static u64 deadline = 0;

    const HMONITOR m = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!g_display_known || m != monitor || fps != known_fps) {
        g_display_known = true;
        monitor = m;
        known_fps = fps;
        interval = choose_swap_interval(hwnd, fps, &locked_fps);
        g_period = (u64)((double)platform_get_freq() / (interval ? locked_fps : fps));
        g_owed = 0;
    }
    if (g_behind) g_behind--;
    if (interval && skip_frame()) return;

    const u64 freq = platform_get_freq(), ready = platform_get_ticks();
    if (interval) {
        // The swap waits for the display. The timer, slightly faster, matters only
        // when it does not, as for a hidden window.
        SwapBuffers(hdc);
        wait_until(deadline + (u64)((double)freq / (locked_fps * 1.001)), freq);
        deadline = platform_get_ticks();
        if (g_last) count_late(deadline - g_last);
    } else {
        const u64 period = (u64)((double)freq / fps);
        deadline += period;
        wait_until(deadline, freq);
        SwapBuffers(hdc);
        // Too late to catch up: start again from here. Waiting for a refresh is not late
        const u64 late = g_vsync == PACER_VSYNC_ON ? period * 5u / 2u : period * 3u / 2u, over = platform_get_ticks() - deadline;
        if (over > period && over < period * (LATE_MOST + 1u)) g_behind = LATE_MOST;
        if (platform_get_ticks() > deadline + late) deadline = platform_get_ticks();
    }
    const u64 now = platform_get_ticks();

    if (g_last) {
        const double frame_ms = (double)(now - g_last) * 1000.0 / freq, opengl_ms = (double)g_driver_ticks * 1000.0 / freq;
        const double work_ms = (double)(ready - g_last) * 1000.0 / freq - opengl_ms;
        rate_frame(frame_ms, work_ms);
        if (g_stats) stat_frame(frame_ms, work_ms, opengl_ms);
    }
    g_driver_ticks = 0;
    g_last = now;
}
