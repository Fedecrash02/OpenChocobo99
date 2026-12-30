#include "settings.h"
#include "engine/core/platform.h"
#include "engine/gpu/frame_pacer.h"
#include "engine/gpu/gpu.h"
#include "engine/gpu/hires.h"
#include "engine/gpu/overlay.h"
#include "runtime/ps1_draw_distance.h"
#include "runtime/ps1_fps60.h"
#include "runtime/ps1_hw.h"
#include "runtime/ps1_racers.h"
#include "runtime/ps1_speed_unit.h"
#include "runtime/ps1_subpixel.h"
#include "runtime/ps1_unlock.h"
#include "runtime/ps1_widescreen.h"
#include <stdio.h>
#include <string.h>

static int  g_value[SETTING_COUNT];     /* in use */
static int  g_saved[SETTING_COUNT];     /* in the file */
static bool g_overridden[SETTING_COUNT];
static bool g_original = false;
static char g_path[1024];
static bool g_opengl = true;            /* until the hardware renderer refuses to start */

int  setting_get(setting_t s) { return g_value[s]; }
bool setting_available(setting_t s) { return g_opengl || !setting_info(s)->needs_opengl; }

static void save(void) {
    if (!settings_file_write(g_path, g_saved)) printf("[SETTINGS] cannot write %s\n", g_path);
}

void settings_load(const char *path) {
    snprintf(g_path, sizeof(g_path), "%s", path);
    settings_file_read(g_path, g_saved);
    for (int i = 0; i < SETTING_COUNT; i++) if (!g_overridden[i]) g_value[i] = g_saved[i];
}

/* ------------------------------------------------------------------ values -- */

void setting_override(setting_t s, int value) {
    g_value[s] = value;
    g_overridden[s] = true;
}

bool setting_override_text(const char *text) {
    setting_t s;
    int v;
    if (!setting_parse(text, &s, &v)) return false;
    setting_override(s, v);
    return true;
}

void settings_original(void) {
    g_original = true;
    for (int i = 0; i < SETTING_COUNT; i++) setting_override((setting_t)i, 0);
}

void setting_choose(setting_t s, int value) {
    g_value[s] = g_saved[s] = value;
    settings_apply();
    save();
}

void settings_apply(void) {
    static const float SCALE[] = { 1.0f, 2.0f, 4.0f, 0.0f };
    platform_set_fullscreen(g_value[SETTING_FULLSCREEN]);
    ps1_fps60_enable(g_value[SETTING_FPS]);
    ps1_widescreen_format((ps1_format_t)g_value[SETTING_ASPECT]);
    ps1_speed_unit_enable(g_value[SETTING_SPEED_UNIT]);
    ps1_draw_distance_enable(g_value[SETTING_DRAW_DISTANCE]);
    ps1_widescreen_wide_hud(g_value[SETTING_HUD] == 0);
    ps1_widescreen_full_height(!g_original);
    ps1_cdrom_fast_loading(g_value[SETTING_FAST_LOADING]);
    ps1_gpu_remove_loading(g_value[SETTING_FAST_LOADING] == 2);
    ps1_hw_steady_music(!g_original);
    ps1_unlock_enable(g_value[SETTING_UNLOCK]);
    ps1_racers_enable(g_value[SETTING_RACERS]);
    platform_pad_use_sticks(g_value[SETTING_ANALOG]);
    gpu_set_smooth(g_value[SETTING_SMOOTH]);
    gpu_set_integer_scaling(g_value[SETTING_INTEGER]);
    frame_pacer_set_vsync((PacerVsync)g_value[SETTING_VSYNC]);
    overlay_set_scanlines((ScanlineLevel)g_value[SETTING_CRT]);
    overlay_set_counter(g_value[SETTING_COUNTER]);

    const HiresConfig config = {
        .scale = SCALE[g_value[SETTING_SCALE]],
        .anisotropy = 1 << g_value[SETTING_ANISOTROPIC],
        .dither = !g_value[SETTING_DITHERING],
        .bilinear = g_value[SETTING_FILTER],
        .fxaa = g_value[SETTING_FXAA],
        .smooth = g_value[SETTING_SMOOTH]
    };
    bool needed = false;
    for (int i = 0; i < SETTING_COUNT; i++) needed |= setting_info((setting_t)i)->needs_opengl && g_value[i];
    if (needed && g_opengl) g_opengl = hires_enable(&config);
    if (!needed) hires_disable();
    ps1_subpixel_enable(hires_enabled() && g_value[SETTING_SUBPIXEL]);
    ps1_gpu_surfaces_changed();
}
