#include "tim.h"
#include "../engine/core/memory.h"
#include "../engine/gpu/gpu.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

// PS1 GPU 15-bit color (5:5:5:1) BGR555 to 32-bit RGBA
// Bits 0-4: R, 5-9: G, 10-14: B, 15: semi-transparency
// Treat 0x0000 as fully transparent, all other values opaque (0xFF)
// This avoids darkening from alpha=0x80 on semi-transparent black (0x8000)
static inline u32 gpu15_to_rgba(u16 c) {
    u32 r = (c & 0x1F) << 3;
    u32 g = ((c >> 5) & 0x1F) << 3;
    u32 b = ((c >> 10) & 0x1F) << 3;
    u32 a = (c == 0x0000) ? 0x00 : 0xFF;  // Only pure black (0x0000) = transparent
    return (a << 24) | (b << 16) | (g << 8) | r;
}

// PS1 GPU 24-bit color (8:8:8) to 32-bit RGBA
static inline u32 gpu24_to_rgba(u8 r, u8 g, u8 b) {
    return (0xFF << 24) | ((u32)b << 16) | ((u32)g << 8) | r;
}

static TimImage* tim_create(void) {
    return (TimImage*)mem_arena_alloc_zero(mem_asset_arena(), sizeof(TimImage), 16);
}

TimImage* tim_load(const char* filepath) {
    FILE* f = fopen(filepath, "rb");
    if (!f) {
        CR_LOG(CR_LOG_ERROR, "Failed to open TIM file: %s", filepath);
        return NULL;
    }
    
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    
    u8* data = (u8*)mem_arena_alloc(mem_asset_arena(), size, 16);
    if (!data) {
        fclose(f);
        return NULL;
    }
    
    fread(data, 1, size, f);
    fclose(f);
    
    return tim_load_from_memory(data, size);
}

TimImage* tim_load_from_memory(const u8* data, size_t size) {
    // Standard PS1 TIM: 8-byte header (id=0x10, flags)
    if (size < 8) {
        CR_LOG(CR_LOG_ERROR, "TIM file too small");
        return NULL;
    }
    
    const TimHeader* header = (const TimHeader*)data;
    
    // Check magic (id == 0x10)
    if (header->magic != 0x10) {
        CR_LOG(CR_LOG_ERROR, "Invalid TIM magic: 0x%08X", header->magic);
        return NULL;
    }
    
    TimImage* tim = tim_create();
    if (!tim) return NULL;
    
    tim->header = *header;
    tim->bpp = (TimBpp)(header->flags & 0x7);
    tim->has_clut = (header->flags & 0x8) != 0;
    // No has_image bit - image block always follows CLUT (if present) or header
    
    CR_LOG(CR_LOG_DEBUG, "TIM: id=0x%08X, flags=0x%08X, bpp=%d, has_clut=%d", 
           header->magic, header->flags, tim->bpp, tim->has_clut);
    
    const u8* ptr = data + 8;  // 8-byte header
    size_t remaining = size - 8;
    
    // Parse CLUT block if present
    if (tim->has_clut) {
        if (remaining < sizeof(TimBlockHeader)) {
            CR_LOG(CR_LOG_ERROR, "TIM: truncated CLUT header");
            return NULL;
        }
        
        const TimBlockHeader* clut_hdr = (const TimBlockHeader*)ptr;
        tim->clut_header = *clut_hdr;
        
        tim->clut_x = clut_hdr->dx;
        tim->clut_y = clut_hdr->dy;
        tim->clut_w = clut_hdr->w;
        tim->clut_h = clut_hdr->h;
        
        tim->clut_size = tim->clut_w * tim->clut_h;
        size_t clut_data_size = tim->clut_size * 2;  // 16-bit per entry
        u32 expected_clut_size = clut_hdr->size;
        
        // clut_hdr->size includes the 12-byte header
        if (expected_clut_size < 12 || expected_clut_size > remaining) {
            CR_LOG(CR_LOG_WARN, "TIM: CLUT size %u suspicious, clamping to remaining %zu", expected_clut_size, remaining);
            expected_clut_size = (u32)remaining;
        }
        
        ptr += sizeof(TimBlockHeader);
        remaining -= sizeof(TimBlockHeader);
        
        size_t available_clut_data = expected_clut_size - 12;
        if (available_clut_data < clut_data_size) {
            CR_LOG(CR_LOG_WARN, "TIM: CLUT data truncated (need %zu, have %zu)", clut_data_size, available_clut_data);
            clut_data_size = available_clut_data;
            tim->clut_size = clut_data_size / 2;
        }
        
        tim->clut_data = (u16*)mem_arena_alloc(mem_asset_arena(), clut_data_size, 4);
        memcpy(tim->clut_data, ptr, clut_data_size);
        
        ptr += clut_data_size;
        remaining -= clut_data_size;
        
        CR_LOG(CR_LOG_DEBUG, "TIM: CLUT at (%d,%d) %dx%d (%zu entries, header size=%u)", 
               tim->clut_x, tim->clut_y, tim->clut_w, tim->clut_h, tim->clut_size, clut_hdr->size);
    }
    
    // Parse Image block (always present after CLUT or header)
    if (remaining < sizeof(TimBlockHeader)) {
        CR_LOG(CR_LOG_ERROR, "TIM: truncated image header");
        return NULL;
    }
    
    const TimBlockHeader* img_hdr = (const TimBlockHeader*)ptr;
    tim->img_header = *img_hdr;
    
    tim->img_x = img_hdr->dx;
    tim->img_y = img_hdr->dy;
    tim->img_w = img_hdr->w;
    tim->img_h = img_hdr->h;
    
    u32 expected_img_size = img_hdr->size;
    
    ptr += sizeof(TimBlockHeader);
    remaining -= sizeof(TimBlockHeader);
    
    // Calculate image data size based on BPP and dimensions
    // w is in 16-bit words for 4/8bpp, pixels for 16/24bpp
    u32 pixel_w;
    switch (tim->bpp) {
        case TIM_BPP_4:  pixel_w = tim->img_w * 4; break;  // 4 pixels per 16-bit word
        case TIM_BPP_8:  pixel_w = tim->img_w * 2; break;  // 2 pixels per 16-bit word
        case TIM_BPP_16: pixel_w = tim->img_w; break;      // 1 pixel per 16-bit word
        case TIM_BPP_24: pixel_w = tim->img_w; break;      // w is in pixels
        default: pixel_w = tim->img_w; break;
    }
    u32 pixel_count = pixel_w * tim->img_h;
    
    size_t img_data_size;
    if (tim->bpp == TIM_BPP_24) {
        img_data_size = pixel_count * 3;
    } else {
        img_data_size = (pixel_count / (tim->bpp == TIM_BPP_4 ? 4 : (tim->bpp == TIM_BPP_8 ? 2 : 1))) * 2;
    }
    
    if (expected_img_size < 12 || expected_img_size > remaining + 12) {
        CR_LOG(CR_LOG_WARN, "TIM: Image size %u suspicious, using calculated %zu", expected_img_size, img_data_size);
    }
    
    size_t available_img_data = remaining;
    if (available_img_data < img_data_size) {
        CR_LOG(CR_LOG_WARN, "TIM: image data may be truncated (need %zu, have %zu)", img_data_size, available_img_data);
        img_data_size = available_img_data;
    }
    
    tim->image_data = mem_arena_alloc(mem_asset_arena(), img_data_size, 4);
    memcpy(tim->image_data, ptr, img_data_size);
    tim->image_size = img_data_size;
    
    tim->width = pixel_w;
    tim->height = tim->img_h;
    
    CR_LOG(CR_LOG_DEBUG, "TIM: Image at (%d,%d) %dx%d pixels (%zu bytes, header size=%u, bpp=%d)", 
           tim->img_x, tim->img_y, tim->width, tim->height, img_data_size, img_hdr->size, tim->bpp);
    
    return tim;
}

CrResult tim_convert_to_rgba(TimImage* tim) {
    if (!tim || !tim->image_data || tim->pixels) {
        return tim->pixels ? CR_OK : CR_ERR_INVALID_ARG;
    }
    
    u32 w = tim->width;
    u32 h = tim->height;
    u32 pixel_count = w * h;
    
    tim->pixels = (u32*)mem_arena_alloc(mem_asset_arena(), pixel_count * 4, 16);
    if (!tim->pixels) return CR_ERR_OOM;
    
    const u8* img_data = (const u8*)tim->image_data;
    
    switch (tim->bpp) {
        case TIM_BPP_4: {
            // 4-bit indexed: 4 pixels per 16-bit word
            const u16* src = (const u16*)img_data;
            for (u32 i = 0; i < pixel_count / 4; i++) {
                u16 word = src[i];
                u32 idx0 = word & 0xF;
                u32 idx1 = (word >> 4) & 0xF;
                u32 idx2 = (word >> 8) & 0xF;
                u32 idx3 = (word >> 12) & 0xF;
                
                u32 base = i * 4;
                if (tim->has_clut && tim->clut_data) {
                    tim->pixels[base + 0] = gpu15_to_rgba(tim->clut_data[idx0]);
                    tim->pixels[base + 1] = gpu15_to_rgba(tim->clut_data[idx1]);
                    tim->pixels[base + 2] = gpu15_to_rgba(tim->clut_data[idx2]);
                    tim->pixels[base + 3] = gpu15_to_rgba(tim->clut_data[idx3]);
                } else {
                    // No CLUT - grayscale
                    tim->pixels[base + 0] = (idx0 * 0x11) | (idx0 * 0x11 << 8) | (idx0 * 0x11 << 16) | 0xFF000000;
                    tim->pixels[base + 1] = (idx1 * 0x11) | (idx1 * 0x11 << 8) | (idx1 * 0x11 << 16) | 0xFF000000;
                    tim->pixels[base + 2] = (idx2 * 0x11) | (idx2 * 0x11 << 8) | (idx2 * 0x11 << 16) | 0xFF000000;
                    tim->pixels[base + 3] = (idx3 * 0x11) | (idx3 * 0x11 << 8) | (idx3 * 0x11 << 16) | 0xFF000000;
                }
            }
            break;
        }
        case TIM_BPP_8: {
            // 8-bit indexed: 2 pixels per 16-bit word
            const u16* src = (const u16*)img_data;
            for (u32 i = 0; i < pixel_count / 2; i++) {
                u16 word = src[i];
                u32 idx0 = word & 0xFF;
                u32 idx1 = (word >> 8) & 0xFF;
                
                u32 base = i * 2;
                if (tim->has_clut && tim->clut_data) {
                    tim->pixels[base + 0] = gpu15_to_rgba(tim->clut_data[idx0]);
                    tim->pixels[base + 1] = gpu15_to_rgba(tim->clut_data[idx1]);
                } else {
                    tim->pixels[base + 0] = (idx0 << 16) | (idx0 << 8) | idx0 | 0xFF000000;
                    tim->pixels[base + 1] = (idx1 << 16) | (idx1 << 8) | idx1 | 0xFF000000;
                }
            }
            break;
        }
        case TIM_BPP_16: {
            // 16-bit direct (5:5:5:1)
            const u16* src = (const u16*)img_data;
            for (u32 i = 0; i < pixel_count; i++) {
                tim->pixels[i] = gpu15_to_rgba(src[i]);
            }
            break;
        }
        case TIM_BPP_24: {
            // 24-bit direct (8:8:8)
            const u8* src = img_data;
            for (u32 i = 0; i < pixel_count; i++) {
                u8 r = src[i * 3 + 0];
                u8 g = src[i * 3 + 1];
                u8 b = src[i * 3 + 2];
                tim->pixels[i] = gpu24_to_rgba(r, g, b);
            }
            break;
        }
    }
    
    return CR_OK;
}

CrResult tim_save_png(TimImage* tim, const char* filepath) {
    if (!tim || !tim->pixels) {
        return CR_ERR_INVALID_ARG;
    }
    
    // Use stb_image_write (header-only)
    // For now, write a simple PPM as fallback
    FILE* f = fopen(filepath, "wb");
    if (!f) return CR_ERR_IO;
    
    fprintf(f, "P6\n%u %u\n255\n", tim->width, tim->height);
    for (u32 y = 0; y < tim->height; y++) {
        for (u32 x = 0; x < tim->width; x++) {
            u32 p = tim->pixels[y * tim->width + x];
            fputc(p & 0xFF, f);         // R
            fputc((p >> 8) & 0xFF, f);  // G
            fputc((p >> 16) & 0xFF, f); // B
        }
    }
    fclose(f);
    return CR_OK;
}

void tim_free(TimImage* tim) {
    // Memory is arena-allocated, will be freed with arena
    (void)tim;
}

Color32 tim_decode_pixel(const TimImage* tim, u32 x, u32 y) {
    if (!tim || !tim->pixels || x >= tim->width || y >= tim->height) {
        return (Color32){0, 0, 0, 0};
    }
    u32 p = tim->pixels[y * tim->width + x];
    return (Color32){p & 0xFF, (p >> 8) & 0xFF, (p >> 16) & 0xFF, (p >> 24) & 0xFF};
}

u32 tim_vram_to_linear(u16 x, u16 y, u16 vram_width) {
    return y * vram_width + x;
}

void tim_linear_to_vram(u32 linear, u16 vram_width, u16* x, u16* y) {
    *y = linear / vram_width;
    *x = linear % vram_width;
}

struct GpuTexture* tim_create_gpu_texture(const TimImage* tim) {
    if (!tim || !tim->pixels || tim->width == 0 || tim->height == 0) {
        return NULL;
    }
    
    // tim->pixels is u32* in RGBA8888 format
    // gpu_texture_create expects u8* rgba_pixels
    return (struct GpuTexture*)gpu_texture_create((const u8*)tim->pixels, tim->width, tim->height);
}