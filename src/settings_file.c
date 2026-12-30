/* The table of the options and their file, settings.ini. Nothing here depends on the rest
 * of the port: the launcher uses the same table and the same file. */
#include "settings.h"
#include <stdio.h>
#include <string.h>

#define OFF_ON { "Off", "On" }

static const setting_info_t INFO[SETTING_COUNT] = {
    [SETTING_FULLSCREEN]    = { "fullscreen", "Fullscreen", OFF_ON, 0, { "Fill the whole screen,", "without a window." }, false },
    [SETTING_ASPECT]        = { "aspect_ratio", "Aspect Ratio", { "4:3", "16:9", "16:10" }, 1, { "4:3: as on the console.", "16:9 and 16:10: a wider view." }, false },
    [SETTING_HUD]           = { "hud_position", "HUD Position", { "Wide", "4:3" }, 0, { "In wide races: at the sides of the", "screen, or closer to the middle." }, false },
    [SETTING_SPEED_UNIT]    = { "speed_unit", "Speed Unit", { "mph", "km/h" }, 0, { "Miles or kilometres per hour,", "for the speed during a race." }, false },
    [SETTING_FPS]           = { "fps", "FPS", { "30", "60" }, 1, { "30: as on the console.", "60: smoother races and menus." }, false },
    [SETTING_VSYNC]         = { "vsync", "VSync / Frame Pacer", { "Auto", "On", "Off" }, 0, { "Auto: for 60, 120, 240 Hz.", "On: for 144, 165 Hz or variable." }, false },
    [SETTING_SCALE]         = { "render_scale", "Render Scale", { "Original", "2x", "4x", "Native" }, 3, { "Resolution of the picture.", "Native: that of the window." }, true },
    [SETTING_INTEGER]       = { "integer_scaling", "Integer Scaling", OFF_ON, 0, { "Pixels all of the same size, with", "Render Scale on Original." }, false },
    [SETTING_SMOOTH]        = { "smooth_scaling", "Smooth Scaling", OFF_ON, 1, { "Soften the pixels when the picture", "is enlarged to fit the window." }, false },
    [SETTING_CRT]           = { "crt_scanlines", "CRT / Scanlines", { "Off", "Light", "Strong" }, 0, { "The lines and the phosphors", "of an old television." }, false },
    [SETTING_COUNTER]       = { "fps_counter", "FPS Counter", OFF_ON, 0, { "Images per second and time that", "the game takes for each." }, false },
    [SETTING_FILTER]        = { "texture_filter", "Texture Filter", { "Nearest", "Bilinear" }, 1, { "Nearest: sharp texture pixels.", "Bilinear: softer scenery." }, true },
    [SETTING_ANISOTROPIC]   = { "anisotropic_filtering", "Anisotropic Filtering", { "Off", "2x", "4x", "8x", "16x" }, 4, { "Cleaner textures on the road", "and on distant surfaces." }, true },
    [SETTING_FXAA]          = { "fxaa", "FXAA Anti-Aliasing", OFF_ON, 1, { "Smooth the jagged edges of the", "scenery. Texts stay sharp." }, true },
    [SETTING_SUBPIXEL]      = { "subpixel_precision", "Sub-pixel Precision", OFF_ON, 1, { "Steady scenery: no wobbling edges", "and no bent textures." }, true },
    [SETTING_DITHERING]     = { "dithering", "Dithering", { "On", "Off" }, 1, { "On: dotted shades, as on the console.", "Off: smooth shades of colour." }, true },
    [SETTING_DRAW_DISTANCE] = { "increase_draw_distance", "Increase Draw Distance", OFF_ON, 1, { "Show the scenery of the courses", "as far as it goes." }, false },
    [SETTING_ANALOG]        = { "analog_steering", "Analog Steering", OFF_ON, 1, { "Steer with the left stick", "of the controller." }, false },
    [SETTING_FAST_LOADING]  = { "fast_loading", "Fast Loading", { "Off", "On", "Remove" }, 1, { "On: do not wait for the drive.", "Remove: no loading screen either." }, false },
    [SETTING_UNLOCK]        = { "unlock_all", "Unlock All", OFF_ON, 0, { "All racers and courses, MIRROR MODE.", "The memory card does not change." }, false },
    [SETTING_RACERS]        = { "10_racers", "10 Racers", OFF_ON, 1, { "Ten racers in the Grand Prix.", "With Unlock All, hidden rivals too." }, false },
};

const setting_info_t *setting_info(setting_t s) { return &INFO[s]; }

int setting_values(setting_t s) {
    int n = 0;
    while (n < 6 && INFO[s].value[n]) n++;
    return n;
}

static bool same_text(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a >= 'A' && *a <= 'Z' ? *a + 32 : *a) != (*b >= 'A' && *b <= 'Z' ? *b + 32 : *b)) return false;
    return *a == *b;
}

/* "name = value"; spaces and case do not matter. */
bool setting_parse(const char *text, setting_t *s, int *value) {
    char name[64], word[64];
    if (sscanf(text, " %63[^= \t] = %63[^ \t\r\n;#]", name, word) != 2) return false;
    for (int i = 0; i < SETTING_COUNT; i++) {
        if (!same_text(name, INFO[i].key)) continue;
        for (int v = 0; v < setting_values((setting_t)i); v++)
            if (same_text(word, INFO[i].value[v])) { *s = (setting_t)i; *value = v; return true; }
    }
    return false;
}

void settings_file_read(const char *path, int values[SETTING_COUNT]) {
    for (int i = 0; i < SETTING_COUNT; i++) values[i] = INFO[i].first_run;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        setting_t s;
        int v;
        if (setting_parse(line, &s, &v)) values[s] = v;
        else if (strchr(line, '=')) printf("[SETTINGS] %s: ignored: %s", path, line);
    }
    fclose(f);
}

bool settings_file_write(const char *path, const int values[SETTING_COUNT]) {
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "; Chocobo Racing: written by OPTIONS > GRAPHICS SET-UP\n[graphics]\n");
    for (int i = 0; i < SETTING_COUNT; i++) {
        fprintf(f, "%s = %s\t; ", INFO[i].key, INFO[i].value[values[i]]);
        for (int v = 0; v < setting_values((setting_t)i); v++) fprintf(f, "%s%s", v ? ", " : "", INFO[i].value[v]);
        fprintf(f, "\n");
    }
    return fclose(f) == 0;
}
