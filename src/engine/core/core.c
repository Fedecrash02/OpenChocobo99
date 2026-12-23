#include "core.h"
#include "platform.h"
#include "../gpu/gpu.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void cr_log(CrLogLevel level, const char* file, int line, const char* fmt, ...) {
    const char* level_str[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    va_list args;
    va_start(args, fmt);
    printf("[%s] %s:%d: ", level_str[level], file, line);
    vprintf(fmt, args);
    printf("\n");
    va_end(args);
}

Engine* engine_create(const EngineConfig* config) {
    Engine* engine = (Engine*)mem_arena_alloc(mem_system_arena(), sizeof(Engine), 8);
    if (!engine) return NULL;
    
    memset(engine, 0, sizeof(Engine));
    memcpy(&engine->config, config, sizeof(EngineConfig));
    
    return engine;
}

void engine_destroy(Engine* engine) {
    if (!engine) return;
    engine_shutdown(engine);
}

bool engine_init(Engine* engine) {
    if (!engine || engine->initialized) return false;
    
    // Initialize memory arenas (lazy init already done by accessors)
    mem_system_arena();
    mem_asset_arena();
    mem_frame_arena();
    
    engine->timer = timer_create(engine->config.target_fps);
    if (!engine->timer) {
        CR_LOG(CR_LOG_ERROR, "Failed to create timer");
        return false;
    }
    
    engine->initialized = true;
    engine->running = true;
    
    CR_LOG(CR_LOG_INFO, "Engine initialized");
    CR_LOG(CR_LOG_INFO, "  Window: %ux%u @ %u FPS", 
           engine->config.window_width, engine->config.window_height, engine->config.target_fps);
    CR_LOG(CR_LOG_INFO, "  Asset path: %s", engine->config.asset_path ? engine->config.asset_path : "(none)");
    
    return true;
}

void engine_shutdown(Engine* engine) {
    if (!engine) return;
    engine->running = false;
    engine->initialized = false;
    if (engine->timer) {
        timer_destroy(engine->timer);
        engine->timer = NULL;
    }
    mem_track_dump();
    CR_LOG(CR_LOG_INFO, "Engine shutdown");
}

int engine_run(Engine* engine) {
    if (!engine || !engine->initialized) return -1;
    
    // Create window if not already created
    if (!platform_window_running()) {
        if (!platform_create_window(engine->config.window_title, 
                                     engine->config.window_width, 
                                     engine->config.window_height,
                                     engine->config.fullscreen)) {
            CR_LOG(CR_LOG_ERROR, "Failed to create window");
            return -1;
        }
    }
    
    // Initialize GPU
    gpu_init(RENDER_BACKEND_OPENGL, platform_get_window_handle(), 
             engine->config.window_width, engine->config.window_height);
    
    CR_LOG(CR_LOG_INFO, "Starting main loop");
    
    while (engine->running && platform_pump_events()) {
        mem_frame_begin();
        
        timer_start_frame(engine->timer);
        f64 dt = timer_get_delta(engine->timer);
        
        // Update callback
        // TODO: call update callback
        
        // Render
        gpu_begin_frame();
        gpu_clear(0, 0, 0);
        
        // TODO: call render callback
        
        gpu_end_frame();
        gpu_present(engine->config.vsync);
        
        timer_end_frame(engine->timer);
        
        mem_frame_end();
    }
    
    gpu_shutdown();
    platform_destroy_window();
    
    return 0;
}

void engine_set_update_callback(Engine* engine, EngineUpdateFn fn) {
    (void)engine; (void)fn;
}

void engine_set_render_callback(Engine* engine, EngineRenderFn fn) {
    (void)engine; (void)fn;
}

CrResult engine_load_assets(Engine* engine, const char* path) {
    (void)engine;
    if (!path) return CR_ERR_INVALID_ARG;
    CR_LOG(CR_LOG_INFO, "Loading assets from: %s", path);
    return CR_OK;
}

void engine_unload_assets(Engine* engine) {
    (void)engine;
}

void engine_log(CrLogLevel level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    printf("\n");
    va_end(args);
}