#ifndef SETTINGS_H
#define SETTINGS_H
/* Options of the port: the entries of the "Graphics Set-up" screen, their file and the
 * parts of the port that they switch on.
 *
 * settings.ini, next to the executable, holds what the player chose in that screen;
 * what is not in the file has the value for a first run. Options on the command line
 * are stronger, but only for the session: they never end up in the file. With every
 * option at its first value the port shows the picture of the console, drawn by the
 * software rasteriser. */
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* In the order of the screen. Up to SETTING_DRAW_DISTANCE they are about the picture, and
 * can be changed during a race too. */
typedef enum {
    SETTING_FULLSCREEN, SETTING_ASPECT, SETTING_HUD, SETTING_SPEED_UNIT, SETTING_FPS, SETTING_VSYNC,
    SETTING_SCALE, SETTING_INTEGER, SETTING_SMOOTH, SETTING_CRT, SETTING_COUNTER,
    SETTING_FILTER, SETTING_ANISOTROPIC, SETTING_FXAA, SETTING_SUBPIXEL,
    SETTING_DITHERING, SETTING_DRAW_DISTANCE, SETTING_ANALOG, SETTING_FAST_LOADING,
    SETTING_UNLOCK, SETTING_RACERS,
    SETTING_COUNT
} setting_t;

typedef struct {
    const char *key;                    /* in the file and after --set */
    const char *label;
    const char *value[6];               /* the first is that of the console; NULL after the last */
    int         first_run;              /* without a file */
    const char *help[2];
    bool        needs_opengl;           /* the hardware renderer (engine/gpu/hires.h) */
} setting_info_t;

const setting_info_t *setting_info(setting_t s);
int  setting_values(setting_t s);
int  setting_get(setting_t s);          /* index of the value in use */
bool setting_available(setting_t s);    /* false: this computer cannot do it */

/* The file (settings_file.c). A key that is not in it has its value for a first run. */
bool setting_parse(const char *text, setting_t *s, int *value);     /* "name = value" */
void settings_file_read(const char *path, int values[SETTING_COUNT]);
bool settings_file_write(const char *path, const int values[SETTING_COUNT]);

/* From the menu: used at once and saved. */
void setting_choose(setting_t s, int value);

/* For this session only. name=value, with the names of the file; false if unknown. */
void setting_override(setting_t s, int value);
bool setting_override_text(const char *text);

/* --original: everything as on the console, down to the music that slows down when the
 * drive is busy. For comparisons. */
void settings_original(void);

/* path: the file to use from now on; its values go below those already overridden. */
void settings_load(const char *path);

/* Switches everything on or off. After gpu_init(). */
void settings_apply(void);

#ifdef __cplusplus
}
#endif
#endif
