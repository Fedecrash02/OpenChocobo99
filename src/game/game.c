#include "game.h"
#include "engine/core/core.h"
#include "engine/gpu/gpu.h"
#include "formats/tim.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static bool g_initialized = false;
static TimImage* g_story_tim = NULL;
static GpuTexture* g_test_texture = NULL;

// Forward declaration of fallback test texture function
static GpuTexture* create_test_texture(void);

// Helper to load and upload TIM to VRAM
static GpuTexture* load_and_upload_tim(const char* filepath) {
    TimImage* tim = tim_load(filepath);
    if (!tim) {
        printf("Failed to load TIM: %s\n", filepath);
        return NULL;
    }
    
    // Convert to RGBA pixels for our OpenGL backend
    if (tim_convert_to_rgba(tim) != CR_OK) {
        printf("Failed to convert TIM to RGBA: %s\n", filepath);
        tim_free(tim);
        return NULL;
    }
    
    // Create GpuTexture from converted pixels
    GpuTexture* tex = tim_create_gpu_texture(tim);
    if (!tex) {
        printf("Failed to create GpuTexture from TIM: %s\n", filepath);
        tim_free(tim);
        return NULL;
    }
    
    g_story_tim = tim;
    printf("Loaded and uploaded TIM: %s (id=%u, %ux%u)\n", filepath, tex->id, tex->width, tex->height);
    return tex;
}

bool game_init(Engine* engine, const char* asset_path) {
    (void)engine;
    if (g_initialized) return true;
    
    printf("Initializing Chocobo Racing game...\n");
    
    gpu_set_ps1_resolution(320, 240);
    
        // Load STORY_J.TIM (extracted from PS1 game disc)
        const char* tim_path = "STORY/STORY_J.TIM";
    g_test_texture = load_and_upload_tim(tim_path);
    
    if (g_test_texture) {
        // Cache texture in VRAM lookup
        gpu_vram_cache_texture_id(g_test_texture->id, 0, 0);
    } else {
        printf("Failed to load STORY_J.TIM, falling back to test texture\n");
        g_test_texture = create_test_texture();
    }
    
    g_initialized = true;
    return true;
}

void game_shutdown(void) {
    if (!g_initialized) return;
    printf("Shutting down game...\n");
    if (g_story_tim) {
        tim_free(g_story_tim);
        g_story_tim = NULL;
    }
    if (g_test_texture) {
        gpu_texture_destroy(g_test_texture);
        g_test_texture = NULL;
    }
    g_initialized = false;
}

// Create a simple test texture (checkerboard pattern) - kept as fallback
static GpuTexture* create_test_texture(void) {
    const u32 width = 128;
    const u32 height = 128;
    u32* pixels = (u32*)malloc(width * height * 4);
    if (!pixels) return NULL;
    
    for (u32 y = 0; y < height; y++) {
        for (u32 x = 0; x < width; x++) {
            u32 idx = y * width + x;
            bool checker = ((x / 8) + (y / 8)) % 2 == 0;
            if (checker) {
                pixels[idx] = 0xFFFFFFFF;  // White
            } else {
                pixels[idx] = 0xFF0000FF;  // Red (RGBA = 0xFF0000FF = R=255, G=0, B=0, A=255)
            }
        }
    }
    
    GpuTexture* tex = gpu_texture_create((u8*)pixels, width, height);
    free(pixels);
    return tex;
}

void game_render(f64 dt) {
    (void)dt;
    
    // Begin frame: set projection, bind program/VAO/VBO
    gpu_begin_frame();
    
    // Dark blue clear color for high contrast
    gpu_clear(0x10, 0x18, 0x30);
    
    // Smoke test: draw a POLY_G4 (Gouraud 4-vertex quad) in PS1 coordinate space
    // PS1 resolution 320x240, origin top-left. Centered quad from (40,40) to (160,160).
    // PS1 color word format: R | (G << 8) | (B << 16)
    // V0=top-left (40,40) Red, V1=top-right (160,40) Green
    // V2=bottom-left (40,160) Blue, V3=bottom-right (160,160) Yellow
    {
        u32 packet[8];
        // POLY_G4 cmd_byte = 0x38 (base 0x20 | Gouraud 0x10 | Quad 0x08)
        // packet[0] = cmd | color0 (Red = 0x000000FF)
        packet[0] = (0x38u << 24) | 0x000000FFu;
        // V0: (40, 40)
        packet[1] = ((u32)40 << 16) | 40u;
        // V1: color1 = Green (0x0000FF00), position (160, 40)
        packet[2] = 0x0000FF00u;
        packet[3] = ((u32)40 << 16) | 160u;
        // V2: color2 = Blue (0x00FF0000), position (40, 160)
        packet[4] = 0x00FF0000u;
        packet[5] = ((u32)160 << 16) | 40u;
        // V3: color3 = Yellow (0x00FFFF00), position (160, 160)
        packet[6] = 0x00FFFF00u;
        packet[7] = ((u32)160 << 16) | 160u;
        
        gpu_submit_primitive(packet, 8);
    }
    
    // Draw textured POLY_FT4 using the loaded TIM texture
    if (g_test_texture) {
        // Bind the test texture to texture unit 0
        gpu_texture_bind(g_test_texture, 0);
        
        // Draw centered quad using TIM dimensions (adjust for 320x240 screen)
        // STORY_J.TIM dimensions: let's use reasonable coords
        u32 w = g_test_texture->width;
        u32 h = g_test_texture->height;
        u32 cx = 160; // center X
        u32 cy = 120; // center Y
        u32 x0 = (cx > w/2) ? cx - w/2 : 0;
        u32 y0 = (cy > h/2) ? cy - h/2 : 0;
        u32 x1 = (x0 + w <= 320) ? x0 + w : 320;
        u32 y1 = (y0 + h <= 240) ? y0 + h : 240;
        
        u32 packet[9];
        packet[0] = (0x2Cu << 24) | 0x00808080u;  // cmd=POLY_FT4 (base|quad|textured), color=neutral gray (0x80=128)
        // V0: position (x0, y0), UV (0,0)
        packet[1] = ((u32)y0 << 16) | x0;
        packet[2] = (0u << 16) | (0u << 8) | 0u;
        // V1: position (x1, y0), UV (255, 0)
        packet[3] = ((u32)y0 << 16) | x1;
        packet[4] = (0u << 16) | (0u << 8) | 255u;
        // V2: position (x0, y1), UV (0, 255)
        packet[5] = ((u32)y1 << 16) | x0;
        packet[6] = (0u << 16) | (255u << 8) | 0u;
        // V3: position (x1, y1), UV (255, 255)
        packet[7] = ((u32)y1 << 16) | x1;
        packet[8] = (0u << 16) | (255u << 8) | 255u;
        
        gpu_submit_primitive(packet, 9);
    }
    
    // End frame: flush batch and present
    gpu_end_frame();
}

    // Per-frame update (stub for now)
    void game_update(f64 dt) {
        (void)dt;
    }