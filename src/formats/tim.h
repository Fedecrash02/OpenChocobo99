#pragma once

#include "../engine/core/types.h"

// Forward declaration to break circular dependency
struct GpuTexture;

// PS1 TIM (Texture Image) format
// Reference: PSX Developer Documentation, nocash psx-spx
// Standard layout: 8-byte header (id=0x10, flags), optional CLUT block, then Image block

typedef enum {
    TIM_BPP_4  = 0,  // 4-bit (CLUT required)
    TIM_BPP_8  = 1,  // 8-bit (CLUT required)
    TIM_BPP_16 = 2,  // 16-bit direct color (5:5:5:1)
    TIM_BPP_24 = 3,  // 24-bit direct color (8:8:8)
} TimBpp;

typedef struct {
    u16 x, y;       // Position in VRAM
    u16 w, h;       // Dimensions
} TimRect;

typedef struct {
    u32 magic;          // 0x10
    u32 flags;          // Bit 0-2: BPP (0=4bpp, 1=8bpp, 2=16bpp, 3=24bpp), Bit 3: Has CLUT (0x8)
} TimHeader;

typedef struct {
    u32 size;           // Size including this 12-byte header (in bytes)
    u16 dx, dy;         // VRAM destination position
    u16 w, h;           // Dimensions (w in 16-bit words for 4/8bpp, pixels for 16/24bpp)
} TimBlockHeader;

typedef struct {
    TimHeader header;
    bool has_clut;
    TimBpp bpp;
    
    // CLUT block
    TimBlockHeader clut_header;
    u16 clut_x, clut_y, clut_w, clut_h;
    u16* clut_data;     // CLUT entries (16-bit BGR555 each)
    size_t clut_size;   // Number of entries
    
    // Image block
    TimBlockHeader img_header;
    u16 img_x, img_y, img_w, img_h;
    void* image_data;   // Raw image data
    size_t image_size;  // Size in bytes
    
    // Decoded data (converted to 32-bit RGBA)
    u32 width;
    u32 height;
    u32* pixels;        // RGBA8888 pixels
} TimImage;

// Load TIM from file
TimImage* tim_load(const char* filepath);
TimImage* tim_load_from_memory(const u8* data, size_t size);

// Convert to RGBA8888
CrResult tim_convert_to_rgba(TimImage* tim);

// Save as PNG (requires stb_image_write)
CrResult tim_save_png(TimImage* tim, const char* filepath);

// Free resources
void tim_free(TimImage* tim);

// Utility: decode single pixel from TIM data
Color32 tim_decode_pixel(const TimImage* tim, u32 x, u32 y);

// VRAM coordinate conversion
u32 tim_vram_to_linear(u16 x, u16 y, u16 vram_width);
void tim_linear_to_vram(u32 linear, u16 vram_width, u16* x, u16* y);

// Create GPU texture from TimImage (requires tim_convert_to_rgba to be called first)
// Uses forward declaration of struct GpuTexture from above
struct GpuTexture* tim_create_gpu_texture(const TimImage* tim);