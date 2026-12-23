#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <assert.h>

// Fixed-width integer types (C99 stdint.h)
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef float    f32;
typedef double   f64;

// PS1-specific types
typedef u32 PS1Ptr;      // PS1 memory address (0x80000000-0x80200000)
typedef u32 GPUPrim;     // GPU primitive packet
typedef u32 GTEVector;   // GTE vector register

// Math types
typedef struct { f32 x, y, z; } Vec3;
typedef struct { f32 x, y, z, w; } Vec4;
typedef struct { f32 m[4][4]; } Mat4;
typedef struct { s16 x, y, z; } SVec3;
typedef struct { s16 x, y; } SVec2;

// Color types
typedef struct { u8 r, g, b, a; } Color32;
typedef struct { u16 r, g, b, a; } Color64;  // 16-bit per channel for HDR

// PS1 GPU color (24-bit RGB + 8-bit code)
typedef struct { u8 r, g, b, code; } GPUColor;

// Rectangle
typedef struct { s16 x, y, w, h; } Rect16;
typedef struct { f32 x, y, w, h; } Rectf;

// Utility macros
#define ARRAY_COUNT(arr) (sizeof(arr) / sizeof((arr)[0]))
#define ALIGN_UP(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((a) - 1))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, min, max) ((x) < (min) ? (min) : ((x) > (max) ? (max) : (x)))

// PS1 memory layout constants
#define PS1_RAM_START       0x80000000
#define PS1_RAM_SIZE        (2 * 1024 * 1024)  // 2 MB
#define PS1_RAM_END         (PS1_RAM_START + PS1_RAM_SIZE)
#define PS1_BIOS_START      0x1FC00000
#define PS1_BIOS_SIZE       (512 * 1024)
#define PS1_SCRATCHPAD      0x1F800000
#define PS1_SCRATCHPAD_SIZE (1024)
#define PS1_GPU_START       0x1F801810
#define PS1_SPU_START       0x1F801C00
#define PS1_CDROM_START     0x1F801800
#define PS1_TIMER_START     0x1F801100
#define PS1_INTC_START      0x1F801070
#define PS1_DMA_START       0x1F801080
#define PS1_GTE_START       0x1F801820
#define PS1_MDEC_START      0x1F801820
#define PS1_PAD_START       0x1F801040

// VRAM layout (1 MB = 1024x512 16-bit)
#define PS1_VRAM_W          1024
#define PS1_VRAM_H          512
#define PS1_VRAM_SIZE       (PS1_VRAM_W * PS1_VRAM_H * 2)

// Display modes
#define PS1_NTSC_H          240
#define PS1_NTSC_V          263
#define PS1_PAL_H           256
#define PS1_PAL_V           312

// Result codes
typedef enum {
    CR_OK = 0,
    CR_ERR_GENERIC = -1,
    CR_ERR_OOM = -2,
    CR_ERR_IO = -3,
    CR_ERR_FORMAT = -4,
    CR_ERR_NOT_FOUND = -5,
    CR_ERR_INVALID_ARG = -6,
    CR_ERR_UNSUPPORTED = -7,
} CrResult;

// Logging
typedef enum {
    CR_LOG_DEBUG,
    CR_LOG_INFO,
    CR_LOG_WARN,
    CR_LOG_ERROR,
} CrLogLevel;

void cr_log(CrLogLevel level, const char* file, int line, const char* fmt, ...);
#define CR_LOG(level, ...) cr_log(level, __FILE__, __LINE__, __VA_ARGS__)

// Assertions
#ifdef NDEBUG
    #define CR_ASSERT(cond) ((void)0)
    #define CR_ASSERT_MSG(cond, msg) ((void)0)
#else
    #define CR_ASSERT(cond) assert(cond)
    #define CR_ASSERT_MSG(cond, msg) do { if(!(cond)) { cr_log(CR_LOG_ERROR, __FILE__, __LINE__, "ASSERT: %s", msg); assert(cond); } } while(0)
#endif