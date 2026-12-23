#include "gte.h"

// SIMD/Intrinsics-accelerated GTE operations
// These provide optimized versions of the core GTE functions
// using platform-specific intrinsics where available

// Vector dot product (used by RTPS, NCLIP, etc.)
static inline s32 gte_dot_product(s32 ax, s32 ay, s32 az, s32 bx, s32 by, s32 bz) {
    return ax * bx + ay * by + az * bz;
}

// Vector cross product (used by NCLIP)
static inline void gte_cross_product(
    s32 ax, s32 ay, s32 az,
    s32 bx, s32 by, s32 bz,
    s32* out_x, s32* out_y, s32* out_z) {
    *out_x = ay * bz - az * by;
    *out_y = az * bx - ax * bz;
    *out_z = ax * by - ay * bx;
}

// Clamp a value to 12-bit signed range (PS1 vector limit)
static inline s32 gte_clamp_vec(s32 val) {
    if (val > 2047) return 2047;
    if (val < -2048) return -2048;
    return val;
}

// Fast reciprocal approximation for perspective divide
// Newton-Raphson iteration for 1/x
static inline f32 gte_reciprocal(f32 x) {
    if (x == 0.0f) return 0.0f;
    return 1.0f / x;
}