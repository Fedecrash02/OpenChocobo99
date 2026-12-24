#ifndef PS1_WIDESCREEN_H
#define PS1_WIDESCREEN_H
/* 16:9 or 16:10 races, menus and story (--widescreen). Off by default, and then nothing here has
 * effect, except ps1_widescreen_full_height().
 *
 * The game keeps its own projection and its 320 pixel wide frame buffers. The
 * races are simply seen through a larger window: the visibility tests of the game
 * are told that the screen extends PS1_WIDE_MARGIN pixels further on both sides,
 * and the GPU draws a second, wider copy of the picture on a surface of its own.
 * The HUD moves to the new sides. Menus are flat pictures: the GPU only extends
 * their backdrops (draw_menu_quad in ps1_gpu.c). See logs/widescreen/DESIGN.md and
 * logs/graphics/DESIGN.md. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS1_WIDE_MARGIN 53                      /* 320 + 2 * 53 = 426: 16:9 with square 4:3 pixels */
#define PS1_WIDE_MARGIN_16_10 32                /* 384 x 240 */
#define PS1_WIDE_W      (320 + 2 * PS1_WIDE_MARGIN)
#define PS1_WIDE_BOTTOM 4                       /* rows that the races leave black under the scene: no television showed them */

/* 3D scenes down to the last row of the picture, in 4:3 too. Off by default. */
void ps1_widescreen_full_height(bool on);
bool ps1_widescreen_to_bottom(void);            /* what is being drawn is such a scene */

/* One of the two margins above, or 0: 4:3. */
extern int32_t ps1_wide_margin;

/* In the order of the option "Aspect Ratio". */
typedef enum { PS1_FORMAT_4_3, PS1_FORMAT_16_9, PS1_FORMAT_16_10 } ps1_format_t;
void   ps1_widescreen_format(ps1_format_t format);
double ps1_widescreen_aspect(void);
void ps1_widescreen_wide_hud(bool on);         /* off: the HUD stays within the 4:3 picture */
bool ps1_widescreen_hud_is_wide(void);

/* What is being drawn, as far as the wider picture is concerned: 3D scenes, flat
 * pictures of the menus, or anything else, which stays 4:3 (movies, boot). */
typedef enum { PS1_VIEW_PLAIN, PS1_VIEW_SCENE, PS1_VIEW_MENU } ps1_view_t;
ps1_view_t ps1_widescreen_view(void);

bool ps1_widescreen_story(void);                /* the book, or a picture between two chapters */

/* The GPU draws an untextured quad from x1 to x2. The story is a pop-up book in 3D, and
 * behind it the game draws a sky from -1 to 321; its other pictures are flat. */
void ps1_widescreen_backdrop(int32_t x1, int32_t x2);

/* Hooks in recompiled_out.cpp ------------------------------------------- */

/* End of func_8003F0C8, which derives the clip window and the view frustum of
 * the 3D scene from the rectangle of the viewport. */
void ps1_widescreen_clip_window(void);

/* func_8003E108: list of the map sectors in front of the camera. Returns the
 * list to use instead of the one chosen by the game. */
uint32_t ps1_widescreen_sectors(uint32_t list);

/* func_80029C1C draws a sprite of the scene, centered at x, and marks it as
 * visible. The rules of the game read that mark, so a sprite that shows only in
 * the side bands, or thanks to a longer draw distance, must keep the state it has
 * when it is not drawn. */
uint32_t ps1_widescreen_sprite_begin(uint32_t flags, int32_t x, int32_t depth, uint32_t view);
void ps1_widescreen_sprite_end(uint32_t view);

/* func_800334C0 fills an array of widgets from a template. The one at 0x8007B000
 * holds the HUD of a race or, with other templates, results and messages. */
void ps1_widescreen_layout(uint32_t widgets, uint32_t layout);

/* func_80028C20 draws a widget: how far to move it, in 1/256 of a pixel. The HUD
 * stays at the same distance from the side of the screen it belongs to. */
int32_t ps1_widescreen_widget_x(uint32_t widget);
int32_t ps1_widescreen_widget_y(uint32_t widget);

#ifdef __cplusplus
}
#endif
#endif
