#pragma once

#include "../core/types.h"
#include "../../formats/tim.h"

// PS1 GPU emulation / modern renderer abstraction
// Handles PS1 GPU command packets (polygons, sprites, lines, blits)

// GPU primitive types (matching PS1 GPU command codes)
typedef enum {
    /* Bit-flag encoding per PS1 GPU spec:
       base 0x20 | gouraud<<4 | quad<<3 | textured<<2 | semi_trans<<1 | raw_texture */
    GPU_PRIM_POLY_F3   = 0x20,  // Flat triangle, untextured
    GPU_PRIM_POLY_F4   = 0x28,  // Flat quad, untextured
    GPU_PRIM_POLY_G3   = 0x30,  // Gouraud triangle, untextured
    GPU_PRIM_POLY_G4   = 0x38,  // Gouraud quad, untextured
    GPU_PRIM_POLY_FT3  = 0x24,  // Flat textured triangle
    GPU_PRIM_POLY_FT4  = 0x2C,  // Flat textured quad
    GPU_PRIM_POLY_GT3  = 0x34,  // Gouraud textured triangle
    GPU_PRIM_POLY_GT4  = 0x3C,  // Gouraud textured quad
    GPU_PRIM_SPRITE    = 0x48,  // Sprite (textured quad)
    GPU_PRIM_LINE      = 0x20,  // Line
    GPU_PRIM_LINE_G    = 0x24,  // Gouraud line
    GPU_PRIM_RECT      = 0x6C,  // Filled rectangle
    GPU_PRIM_RECT_G    = 0x70,  // Gouraud filled rectangle
    GPU_PRIM_TILE      = 0x0C,  // Texture tile (blit)
} GpuPrimType;

// Drawing mode flags (PS1 GPU draw mode)
typedef enum {
    GPU_DRAW_SEMI_TRANSP = 0x01,  // Semi-transparency enable
    GPU_DRAW_TEXTURED    = 0x02,  // Texture enable
    GPU_DRAW_DITHER      = 0x10,  // Dithering enable
} GpuDrawMode;

// Renderer backend
typedef enum {
    RENDER_BACKEND_VULKAN,
    RENDER_BACKEND_OPENGL,
    RENDER_BACKEND_COUNT,
} RenderBackend;

// Initialize GPU/renderer
bool gpu_init(RenderBackend backend, void* window_handle, u32 width, u32 height);
void gpu_shutdown(void);

// Begin/end frame
void gpu_begin_frame(void);
void gpu_end_frame(void);

// Clear screen
void gpu_clear(u8 r, u8 g, u8 b);

// Submit a PS1 GPU primitive packet for rendering
void gpu_submit_primitive(u32* packet, u32 size_in_words);

// Present the frame
void gpu_present(bool vsync);

// For the hardware renderer (hires.c), which draws in the window by itself: address of
// an OpenGL function, rectangle of the window for a picture of that aspect ratio
// (y from the bottom), end of the image (buffer swap and pacing). columns, rows: size
// of the picture, for integer scaling, which is what a result of true means; rows 0
// when its pixels are not those of the console, columns 0 just to know the rectangle.
void* gpu_gl_proc(const char* name);
bool gpu_present_area(double aspect, u32 columns, u32 rows, int* x, int* y, int* w, int* h);
void gpu_present_end(double fps);

// Window larger than the image: linear filter instead of the nearest pixel
void gpu_set_smooth(bool smooth);

// Pixels of the console as squares of whole pixels of the window, all alike
void gpu_set_integer_scaling(bool on);

// Show a full RGBA8888 image (PS1 display area), letterboxed to 4:3, and swap
void gpu_present_image(const u32* rgba, u32 w, u32 h, double aspect, double fps);

// Alias for compatibility
#define gpu_swap() gpu_present(true)

// Get renderer info
const char* gpu_get_backend_name(void);

// Window resize handling
void gpu_resize(u32 width, u32 height);

// Get current framebuffer dimensions
void gpu_get_dimensions(u32* width, u32* height);

// Set PS1 logical resolution for projection matrix (default 320x240)
void gpu_set_ps1_resolution(u32 w, u32 h);

// Texture management (for TIM texture uploads)
typedef struct GpuTexture {
    u32 id;           // OpenGL texture ID
    u32 width;
    u32 height;
    bool has_clut;
} GpuTexture;

// Create/upload an RGBA8888 texture from raw pixel data
GpuTexture* gpu_texture_create(const u8* rgba_pixels, u32 width, u32 height);

// Bind a texture for rendering
void gpu_texture_bind(const GpuTexture* tex, u32 unit);

// Destroy a texture
void gpu_texture_destroy(GpuTexture* tex);

// VRAM / TIM texture management
// Upload a decoded TIM image to VRAM at specified coordinates
u32 gpu_vram_upload_tim(const TimImage* tim, u16 vram_x, u16 vram_y);

// Lookup texture by PS1 TPAGE and CLUT registers
u32 gpu_vram_lookup_texture(u16 tpage, u16 clut);

// Cache an externally-created texture (e.g. programmatic smoke-test texture) in the VRAM lookup table
void gpu_vram_cache_texture_id(u32 tex_id, u16 tpage, u16 clut);

// Clear VRAM texture cache
void gpu_vram_clear_cache(void);

// GP1 command handler (PS1 GPU control port at 0x1F801814)
void gpu_gp1_command(u32 cmd);