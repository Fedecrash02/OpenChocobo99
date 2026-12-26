#pragma once

#include "../core/types.h"
#include <windows.h>

// Swaps the buffers of the window at the given frame rate and waits as needed.
//
// Two clocks may set the pace, never both. When the refresh rate of the display
// is a multiple of the frame rate (within 1.5%) the vertical sync does: the game
// runs at most 0.3% fast on a 60 Hz display and the audio output follows. On any
// other display the performance counter does, and vertical sync is off unless asked
// for: PACER_VSYNC_ON makes each frame wait for the next refresh, without tearing,
// and lets a display with a variable rate follow the game; PACER_VSYNC_OFF never
// waits for the display.
void frame_pacer_present(HWND hwnd, HDC hdc, double fps);

typedef enum { PACER_VSYNC_AUTO, PACER_VSYNC_ON, PACER_VSYNC_OFF } PacerVsync;
void frame_pacer_set_vsync(PacerVsync mode);

// The next frame should be shown soon: who has it ready can present it, and go on with the
// work for the ones after it.
bool frame_pacer_due(void);

// Frames are being lost: better to leave out some of the work.
bool frame_pacer_behind(void);

// The display mode may have changed: read it again at the next frame.
void frame_pacer_display_changed(void);

// The time in between is spent in OpenGL. Drivers let the calls of a frame wait for the
// display to show the one before: counted as work, it would look like a slow game.
void frame_pacer_driver(bool busy);

// The image about to be presented is a new one: not a repeated VBlank.
void frame_pacer_new_image(void);

// New images per second and work per VBlank, updated twice a second.
void frame_pacer_rate(double* fps, double* work_ms);

// Prints the distribution of the frame times every 30 seconds and at exit.
void frame_pacer_enable_stats(void);
