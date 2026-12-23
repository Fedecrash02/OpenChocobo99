#include "memory.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>

#ifdef _WIN32
#include <malloc.h>
#define ALIGNED_ALLOC(alignment, size) _aligned_malloc(size, alignment)
#define ALIGNED_FREE(ptr) _aligned_free(ptr)
#else
#include <stdlib.h>
#define ALIGNED_ALLOC(alignment, size) aligned_alloc(alignment, size)
#define ALIGNED_FREE(ptr) free(ptr)
#endif

static MemArena g_system_arena = {0};
static MemArena g_asset_arena = {0};
static MemArena g_frame_arena = {0};
static MemArena g_scratch_arena = {0};
static bool g_arenas_initialized = false;
static bool g_tracking_enabled = false;

MemArena* mem_arena_create(size_t size, const char* name) {
    MemArena* arena = (MemArena*)malloc(sizeof(MemArena));
    if (!arena) return NULL;
    
    arena->base = (u8*)ALIGNED_ALLOC(64, size);
    if (!arena->base) {
        free(arena);
        return NULL;
    }
    
    arena->ptr = arena->base;
    arena->end = arena->base + size;
    arena->size = size;
    arena->used = 0;
    arena->peak = 0;
    arena->name = name ? name : "unnamed";
    return arena;
}

void mem_arena_destroy(MemArena* arena) {
    if (arena) {
        ALIGNED_FREE(arena->base);
        free(arena);
    }
}

void* mem_arena_alloc(MemArena* arena, size_t size, size_t alignment) {
    if (!arena || size == 0) return NULL;
    
    u8* aligned_ptr = (u8*)(((uintptr_t)arena->ptr + alignment - 1) & ~(alignment - 1));
    u8* new_ptr = aligned_ptr + size;
    
    if (new_ptr > arena->end) {
        CR_LOG(CR_LOG_ERROR, "Arena %s out of memory: requested %zu, available %zu", 
               arena->name, size, arena->end - arena->ptr);
        return NULL;
    }
    
    arena->ptr = new_ptr;
    arena->used += size;
    if (arena->used > arena->peak) arena->peak = arena->used;
    
    return aligned_ptr;
}

void* mem_arena_alloc_zero(MemArena* arena, size_t size, size_t alignment) {
    void* ptr = mem_arena_alloc(arena, size, alignment);
    if (ptr) memset(ptr, 0, size);
    return ptr;
}

MemMarker mem_arena_mark(MemArena* arena) {
    MemMarker m = { arena, arena->ptr - arena->base };
    return m;
}

void mem_arena_rewind(MemArena* arena, MemMarker marker) {
    if (arena != marker.arena) return;
    arena->ptr = arena->base + marker.offset;
    arena->used = marker.offset;
}

void mem_arena_reset(MemArena* arena) {
    if (arena) {
        arena->ptr = arena->base;
        arena->used = 0;
    }
}

// Initialize global arenas
static void init_arenas(void) {
    if (g_arenas_initialized) return;
    
    g_system_arena = *mem_arena_create(64 * 1024 * 1024, "system");      // 64 MB
    g_asset_arena  = *mem_arena_create(256 * 1024 * 1024, "assets");    // 256 MB
    g_frame_arena  = *mem_arena_create(16 * 1024 * 1024, "frame");      // 16 MB
    g_scratch_arena = *mem_arena_create(4 * 1024 * 1024, "scratch");    // 4 MB
    
    g_arenas_initialized = true;
}

MemArena* mem_system_arena(void) {
    init_arenas();
    return &g_system_arena;
}

MemArena* mem_asset_arena(void) {
    init_arenas();
    return &g_asset_arena;
}

MemArena* mem_frame_arena(void) {
    init_arenas();
    return &g_frame_arena;
}

MemArena* mem_scratch_get(void) {
    init_arenas();
    return &g_scratch_arena;
}

MemMarker mem_scratch_mark(void) {
    return mem_arena_mark(&g_scratch_arena);
}

void mem_scratch_rewind(MemMarker marker) {
    mem_arena_rewind(&g_scratch_arena, marker);
}

void mem_track_enable(bool enable) {
    g_tracking_enabled = enable;
}

void mem_track_dump(void) {
    if (!g_arenas_initialized) return;
    
    CR_LOG(CR_LOG_INFO, "=== Memory Tracker ===");
    CR_LOG(CR_LOG_INFO, "System:  %zu / %zu KB (peak %zu KB)", 
           g_system_arena.used / 1024, g_system_arena.size / 1024, g_system_arena.peak / 1024);
    CR_LOG(CR_LOG_INFO, "Assets:  %zu / %zu KB (peak %zu KB)", 
           g_asset_arena.used / 1024, g_asset_arena.size / 1024, g_asset_arena.peak / 1024);
    CR_LOG(CR_LOG_INFO, "Frame:   %zu / %zu KB (peak %zu KB)", 
           g_frame_arena.used / 1024, g_frame_arena.size / 1024, g_frame_arena.peak / 1024);
    CR_LOG(CR_LOG_INFO, "Scratch: %zu / %zu KB (peak %zu KB)", 
           g_scratch_arena.used / 1024, g_scratch_arena.size / 1024, g_scratch_arena.peak / 1024);
}

size_t mem_total_allocated(void) {
    if (!g_arenas_initialized) return 0;
    return g_system_arena.used + g_asset_arena.used + g_frame_arena.used + g_scratch_arena.used;
}

// Frame arena management (call once per frame)
void mem_frame_begin(void) {
    mem_arena_reset(&g_frame_arena);
    mem_arena_reset(&g_scratch_arena);
}

void mem_frame_end(void) {
    // Frame arena automatically reset at next begin
}