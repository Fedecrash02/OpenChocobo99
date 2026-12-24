#pragma once

// Hardware renderer of the PS1 picture (OpenGL 3.3).
//
// The software rasteriser of ps1_gpu.c keeps drawing in VRAM, which stays the
// only truth for the game: textures, palettes, read-back. When one of the graphics
// options needs it, the primitives that go to the frame buffers are also drawn
// here, on surfaces of the desired size, and the window shows those. Textures are
// read from a copy of VRAM, with the palette looked up in the shader.
//
// Coordinates are those of VRAM. Every surface shows x from -HIRES_MARGIN to
// 320 + HIRES_MARGIN. See logs/graphics/DESIGN.md.

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HIRES_MARGIN 53

typedef struct {
    float scale;                // pixels per PS1 pixel; 0 = as many as the window
    int   anisotropy;           // 1 = off, or 2, 4, 8, 16 samples at most
    bool  dither;               // 15 bits per pixel with the pattern of the console
    bool  bilinear;             // textures of the 3D scenes; what is flat stays sharp
    bool  fxaa;                 // same
    bool  smooth;               // window larger than the surface: linear filter
} HiresConfig;

typedef struct {
    float   x, y;
    float   depth;              // > 0: textures with perspective; 0: flat
    float   u, v;
    uint8_t r, g, b;
} HiresVertex;

typedef struct {
    bool     textured, raw, semi, dither;
    bool     copy;              // picture copied from VRAM: black is a colour too
    bool     flat;              // texts, panels, sprites: not filtered
    uint32_t page_x, page_y, bpp;               // bpp: 0 = 4, 1 = 8, 2 = 15 bits
    uint32_t clut_x, clut_y;
    uint32_t blend;                             // 0-3, as in the drawing mode
    uint32_t window;                            // GP0 E2h
    int32_t  u1, v1, u2, v2;                    // texels that belong to the primitive
} HiresPaint;

enum { HIRES_MAIN, HIRES_EXTRA0, HIRES_EXTRA1, HIRES_SURFACES };

// Needs the GL context of gpu_init(). False: the driver cannot do it (logged once).
bool hires_enable(const HiresConfig* config);
void hires_disable(void);
bool hires_enabled(void);

// VRAM must stay at the same address: it is read when a primitive needs it. It is 1024
// halfwords by 1024: the frame buffers are in the first half, the second has only textures.
void hires_vram_changed(const uint16_t* vram, int32_t x, int32_t y, int32_t w, int32_t h);

void hires_target(int surface, int32_t top);    // top: first row that an extra surface holds
void hires_clip(int32_t x1, int32_t y1, int32_t x2, int32_t y2);        // inclusive
void hires_triangle(const HiresPaint* paint, const HiresVertex v[3]);
void hires_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb);

// Before anybody else draws in the window: drawing leaves a surface as the target.
void hires_release(void);

// Shows columns x..x+w, rows y..y+h of a surface and waits for the next VBlank.
void hires_present(int surface, int32_t x, int32_t y, int32_t w, int32_t h, double aspect, double fps);

#ifdef __cplusplus
}
#endif
