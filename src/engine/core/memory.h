#pragma once

#include "types.h"

// Memory arena for linear allocation
typedef struct {
    u8* base;
    u8* ptr;
    u8* end;
    size_t size;
    size_t used;
    size_t peak;
    const char* name;
} MemArena;

typedef struct {
    void* ptr;
    size_t size;
    size_t alignment;
    const char* tag;
    u32 id;
} MemAlloc;

typedef struct {
    MemArena* arena;
    size_t offset;
} MemMarker;

MemArena* mem_arena_create(size_t size, const char* name);
void mem_arena_destroy(MemArena* arena);
void* mem_arena_alloc(MemArena* arena, size_t size, size_t alignment);
void* mem_arena_alloc_zero(MemArena* arena, size_t size, size_t alignment);
MemMarker mem_arena_mark(MemArena* arena);
void mem_arena_rewind(MemArena* arena, MemMarker marker);
void mem_arena_reset(MemArena* arena);

// Scratch arena (frame-temporary allocations)
MemArena* mem_scratch_get(void);
MemMarker mem_scratch_mark(void);
void mem_scratch_rewind(MemMarker marker);

// Global allocators
MemArena* mem_system_arena(void);
MemArena* mem_asset_arena(void);
MemArena* mem_frame_arena(void);
MemArena* mem_scratch_arena(void);

// Frame marker operations (for frame/scratch arenas)
void mem_frame_begin(void);
void mem_frame_end(void);

// Tracking
void mem_track_enable(bool enable);
void mem_track_dump(void);
size_t mem_total_allocated(void);