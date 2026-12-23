#ifndef PS1_MENU60_H
#define PS1_MENU60_H
/* 60 images per second in the menus, part of --60fps.
 *
 * All the menus work at 30 steps per second (VSync(2) in the main loop). They are
 * flat pictures, so the image between two steps is made from what the game sends to
 * the GPU: the primitives of a step are paired with those of the step before, and
 * drawn halfway. The game does not take part: its logic, the speed of the cursor
 * and VRAM do not change. See logs/graphics/DESIGN.md. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ps1_menu60_enable(bool on);

/* True in a menu, with the option on. */
bool ps1_menu60_active(void);

/* From ps1_gpu.c: a GP0 packet other than an image; the display moved to the other
 * frame buffer; draw the image that follows the one on display, if there is one. */
void ps1_menu60_packet(const uint32_t *words, uint32_t count);
void ps1_menu60_flip(void);
bool ps1_menu60_draw(void);

#ifdef __cplusplus
}
#endif
#endif
