#pragma once

#include <stdbool.h>

// What goes over the finished picture, in the pixels of the window: the scanlines of a
// television and the frame counter. It works with both renderers.

typedef enum { SCANLINES_OFF, SCANLINES_LIGHT, SCANLINES_STRONG } ScanlineLevel;

void overlay_set_scanlines(ScanlineLevel level);
void overlay_set_counter(bool on);

// The picture fills this area of the window, from the top left corner.
void overlay_draw(int x, int y, int w, int h, int window_h);
