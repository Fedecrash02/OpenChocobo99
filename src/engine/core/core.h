#pragma once

#include "types.h"
#include "memory.h"
#include "timing.h"

// Engine initialization and shutdown
typedef struct {
    const char* window_title;
    u32 window_width;
    u32 window_height;
    bool fullscreen;
    bool vsync;
    u32 target_fps;
    const char* asset_path;  // Path to extracted game assets
} EngineConfig;

typedef struct {
    EngineConfig config;
    Timer* timer;
    bool running;
    bool initialized;
} Engine;

Engine* engine_create(const EngineConfig* config);
void engine_destroy(Engine* engine);
bool engine_init(Engine* engine);
void engine_shutdown(Engine* engine);
int engine_run(Engine* engine);

// Frame callbacks
typedef void (*EngineUpdateFn)(Engine* engine, f64 dt);
typedef void (*EngineRenderFn)(Engine* engine, f64 dt);

void engine_set_update_callback(Engine* engine, EngineUpdateFn fn);
void engine_set_render_callback(Engine* engine, EngineRenderFn fn);

// Asset loading
CrResult engine_load_assets(Engine* engine, const char* path);
void engine_unload_assets(Engine* engine);

// Logging
void engine_log(CrLogLevel level, const char* fmt, ...);