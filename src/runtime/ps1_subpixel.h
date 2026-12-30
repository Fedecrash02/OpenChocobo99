#ifndef PS1_SUBPIXEL_H
#define PS1_SUBPIXEL_H
/* Sub-pixel precision of the 3D scenery. Off by default, and then nothing here has
 * effect.
 *
 * The GTE rounds every projected vertex to a whole pixel and drops its depth: this is
 * why the scenery of the PS1 wobbles and its textures bend. Here the exact values
 * follow each vertex on its way from the GTE to the packet for the GPU, through the
 * registers and the memory used by the renderer of the game (0x80041BF4, interpreted).
 * Whoever reads a word checks that it still holds the coordinates of that vertex, so
 * nothing has to be tracked elsewhere: at worst the rounded values are used. */
#include <stdbool.h>
#include <stdint.h>
#include "ps1_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

extern bool ps1_subpixel_on;

/* The most that the corner of a sprite can be from where the game puts it, in pixels. */
#define PS1_SPRITE_ROUNDING 6.0f

void ps1_subpixel_enable(bool on);

/* Two sets of memory: 1 while ps1_fps60.c draws the image between two steps. */
void ps1_subpixel_select(int set);

/* ps1_gte.c: vertex just projected and pushed in the SXY queue, as rounded there. */
void ps1_subpixel_projected(uint32_t rounded, double x, double y, double depth);
/* NCLIP: sign of the exact area of the last three vertices, 0 if unknown. */
int  ps1_subpixel_area(const uint32_t rounded[3]);

/* mips_interp.c: instructions that move a word. gte is the data register. */
void ps1_subpixel_load(uint32_t reg, uint32_t addr, uint32_t value);
void ps1_subpixel_store(uint32_t reg, uint32_t addr, uint32_t value);
void ps1_subpixel_from_gte(uint32_t reg, uint32_t gte, uint32_t value);
void ps1_subpixel_to_gte(uint32_t reg, uint32_t gte, uint32_t value);
void ps1_subpixel_store_gte(uint32_t gte, uint32_t addr, uint32_t value);

/* Sprites of a race: the game puts together their parts with whole numbers, and far away, where
 * they are a few pixels tall, they lose their shape. Hooks in func_80029C1C, before a sprite is
 * drawn: its position in the space of the camera (x, y, z), and what the view adds to z followed
 * by its focal length; and in func_800291E4, for each part: its packet, the part, the sprite and
 * how it is drawn (scale x and y, position, angle). */
void ps1_subpixel_sprite_at(uint32_t position, uint32_t view);
void ps1_subpixel_sprite(uint32_t packet, uint32_t part, uint32_t sprite, uint32_t how);
void ps1_subpixel_sprite_done(void);

/* Exact coordinates of the vertex whose word is at addr, NULL if unknown. */
const ps1_precise_t *ps1_subpixel_find(uint32_t addr, uint32_t value);

#ifdef __cplusplus
}
#endif

#endif
