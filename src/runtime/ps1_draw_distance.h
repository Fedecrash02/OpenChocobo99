#ifndef PS1_DRAW_DISTANCE_H
#define PS1_DRAW_DISTANCE_H
/* Whole courses in view ("Increase Draw Distance"). Off by default, and then nothing
 * here has effect.
 *
 * The game stops the scenery at a distance that a table gives for each section of a
 * course and direction, looks for it only in the 8 map sectors around the camera and
 * cannot draw beyond a depth of 32767. With the option every object in front of the
 * camera is drawn, wherever it is. See logs/graphics/DESIGN.md. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ps1_draw_distance_enable(bool on);

/* Hooks in recompiled_out.cpp ------------------------------------------- */

/* Start of a drawing of the whole scene, in one of 3 buffers. What this option adds
 * goes there: the memory for primitives of the game has no room for it. */
void ps1_draw_distance_frame(uint32_t buffer);

/* func_8003E108: list of the map sectors to visit. The sectors of the game come
 * first, then the others that contain something, from the nearest. here is the entry
 * of the map for the sector of the camera. */
uint32_t ps1_draw_distance_sectors(uint32_t list, uint32_t here);

/* At each step of that list. What the game would not have looked at costs the guest
 * no time, so that its steps last as long as before. */
void ps1_draw_distance_sector(uint32_t entry);

/* Center of an object in the space of the camera, three words at center. The game
 * reads it from registers that saturate at 32767: exact has the whole values. */
void ps1_draw_distance_center(uint32_t center, const uint32_t *exact);

/* The test on the distance. delta: x, limit, z; squares: the same, squared by the GTE,
 * which takes 16 bits. The game then compares the sum of the first and last with the
 * second. */
void ps1_draw_distance_test(uint32_t delta, uint32_t squares);

/* Around the drawing of an object. One that only this option draws is free, as above,
 * and its primitives go to the buffer of this option. */
void ps1_draw_distance_begin(void);
void ps1_draw_distance_end(void);

/* Around the renderer (0x80041BF4). Far objects are drawn smaller and nearer by the
 * same factor, which gives the same picture within the depth that it can sort. */
void ps1_draw_distance_shrink(uint32_t *gte_control);
void ps1_draw_distance_restore(uint32_t *gte_control);

/* func_80029C1C: depth beyond which sprites of the scene are not drawn, and depth at
 * which they are sorted among the objects above. */
#define PS1_SPRITE_DEPTH 18001
int32_t ps1_draw_distance_sprites(void);
int32_t ps1_draw_distance_depth(int32_t depth);

#ifdef __cplusplus
}
#endif
#endif
