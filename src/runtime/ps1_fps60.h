#ifndef PS1_FPS60_H
#define PS1_FPS60_H
/* Races at 60 images per second (--60fps). Off by default, and then nothing
 * here has effect.
 *
 * The rules of the game keep running 30 times per second. After each step the
 * scene is drawn once more, halfway between the last two: camera, sprites and
 * moving objects are moved back by half a step, the game's own drawing code runs
 * on them with the guest clock stopped, the GPU draws on a surface of its own,
 * and the whole guest state is put back. The game cannot notice. The image is
 * shown at the VBlank in which the console would repeat the previous one, so no
 * latency is added. See logs/fps60/DESIGN.md. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ps1_fps60_enable(bool on);

/* Hooks in recompiled_out.cpp, around the loop of func_80030294 that draws the
 * viewports of a race. ctx is the recomp_context of the caller. */
void ps1_fps60_before_draw(uint8_t *rdram, void *ctx);
void ps1_fps60_after_draw(uint8_t *rdram, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
