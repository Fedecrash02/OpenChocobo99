#include "gte.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// PS1 GTE fixed-point macros (Q1.12 for vectors, Q2.30 for matrices)
#define GTE_VECTOR_SHIFT 12
#define GTE_MATRIX_SHIFT 30
#define GTE_VECTOR_MAX   2047   // 12-bit signed range
#define GTE_VECTOR_MIN   -2048

// Convert float to PS1 fixed-point vector (Q1.12)
static inline s32 gte_float_to_vec(f32 val) {
    s32 fixed = (s32)(val * (1 << GTE_VECTOR_SHIFT));
    if (fixed > GTE_VECTOR_MAX) fixed = GTE_VECTOR_MAX;
    if (fixed < GTE_VECTOR_MIN) fixed = GTE_VECTOR_MIN;
    return fixed;
}

// Convert PS1 fixed-point vector to float
static inline f32 gte_vec_to_float(s32 val) {
    return (f32)val / (f32)(1 << GTE_VECTOR_SHIFT);
}

// Convert float to PS1 fixed-point matrix (Q2.30)
static inline s32 gte_float_to_mat(f32 val) {
    return (s32)(val * (1 << GTE_MATRIX_SHIFT));
}

// Convert PS1 fixed-point matrix to float
static inline f32 gte_mat_to_float(s32 val) {
    return (f32)val / (f32)(1 << GTE_MATRIX_SHIFT);
}

// Initialize GTE context
void gte_init(GteContext* ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(GteContext));
    
    // Identity rotation matrix
    ctx->rotation[0][0] = gte_float_to_mat(1.0f);
    ctx->rotation[0][1] = 0;
    ctx->rotation[0][2] = 0;
    ctx->rotation[1][0] = 0;
    ctx->rotation[1][1] = gte_float_to_mat(1.0f);
    ctx->rotation[1][2] = 0;
    ctx->rotation[2][0] = 0;
    ctx->rotation[2][1] = 0;
    ctx->rotation[2][2] = gte_float_to_mat(1.0f);
    
    // Zero translation
    ctx->translation[0] = 0;
    ctx->translation[1] = 0;
    ctx->translation[2] = 0;
    
    // Default light vectors
    ctx->light[0][0] = gte_float_to_vec(0.5f);
    ctx->light[0][1] = gte_float_to_vec(0.5f);
    ctx->light[0][2] = gte_float_to_vec(0.5f);
    ctx->light[1][0] = gte_float_to_vec(-0.5f);
    ctx->light[1][1] = gte_float_to_vec(0.5f);
    ctx->light[1][2] = gte_float_to_vec(-0.5f);
    ctx->light[2][0] = gte_float_to_vec(0.0f);
    ctx->light[2][1] = gte_float_to_vec(-1.0f);
    ctx->light[2][2] = gte_float_to_vec(0.0f);
    
    // Background color (black)
    ctx->far_color[0] = 0;
    ctx->far_color[1] = 0;
    ctx->far_color[2] = 0;
    
    // Default background center
    ctx->background_center[0] = 0;
    ctx->background_center[1] = 0;
    
    CR_LOG(CR_LOG_DEBUG, "GTE initialized");
}

// Set rotation matrix
void gte_set_rotation(GteContext* ctx, const Mat4* rot) {
    if (!ctx || !rot) return;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            ctx->rotation[i][j] = gte_float_to_mat(rot->m[i][j]);
        }
    }
}

// Set translation vector
void gte_set_translation(GteContext* ctx, const Vec3* trans) {
    if (!ctx || !trans) return;
    ctx->translation[0] = gte_float_to_vec(trans->x);
    ctx->translation[1] = gte_float_to_vec(trans->y);
    ctx->translation[2] = gte_float_to_vec(trans->z);
}

// Set light vector (index 0-2)
void gte_set_light(GteContext* ctx, u8 index, const Vec3* vec) {
    if (!ctx || index > 2 || !vec) return;
    ctx->light[index][0] = gte_float_to_vec(vec->x);
    ctx->light[index][1] = gte_float_to_vec(vec->y);
    ctx->light[index][2] = gte_float_to_vec(vec->z);
}

// Set background (far) color
void gte_set_far_color(GteContext* ctx, u8 r, u8 g, u8 b) {
    if (!ctx) return;
    ctx->far_color[0] = r;
    ctx->far_color[1] = g;
    ctx->far_color[2] = b;
}

// Set background center
void gte_set_background_center(GteContext* ctx, s16 x, s16 y) {
    if (!ctx) return;
    ctx->background_center[0] = x;
    ctx->background_center[1] = y;
}

// ============================================
// GTE Operations
// ============================================

// RTPS - Rotate Vector (3x3 matrix * vector)
void gte_rtps(GteContext* ctx, const SVec3* v_in, SVec3* v_out) {
    if (!ctx || !v_in || !v_out) return;
    
    s32 x = v_in->x, y = v_in->y, z = v_in->z;
    s32* m = ctx->rotation[0];
    
    // Matrix-vector multiply in Q2.30 * Q1.12 -> Q1.12 result
    s32 out_x = ((s64)m[0] * x + (s64)m[1] * y + (s64)m[2] * z) >> GTE_VECTOR_SHIFT;
    s32 out_y = ((s64)m[3] * x + (s64)m[4] * y + (s64)m[5] * z) >> GTE_VECTOR_SHIFT;
    s32 out_z = ((s64)m[6] * x + (s64)m[7] * y + (s64)m[8] * z) >> GTE_VECTOR_SHIFT;
    
    v_out->x = (s16)CLAMP(out_x, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    v_out->y = (s16)CLAMP(out_y, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    v_out->z = (s16)CLAMP(out_z, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    
    // Store in MAC registers for subsequent ops
    ctx->ir0 = out_x;
    ctx->ir1 = out_y;
    ctx->ir2 = out_z;
    ctx->ir3 = 0;
}

// NCLIP - Normal Clip (plane normal dot product, for backface culling)
s32 gte_nclip(GteContext* ctx, const SVec3* v0, const SVec3* v1, const SVec3* v2) {
    if (!ctx || !v0 || !v1 || !v2) return 0;
    
    // Compute edges
    s32 ex = v1->x - v0->x;
    s32 ey = v1->y - v0->y;
    s32 ez = v1->z - v0->z;
    
    s32 fx = v2->x - v0->x;
    s32 fy = v2->y - v0->y;
    s32 fz = v2->z - v0->z;
    
    // Cross product edges x fx
    s32 nx = ey * fz - ez * fy;
    s32 ny = ez * fx - ex * fz;
    s32 nz = ex * fy - ey * fx;
    
    // Dot with view vector (0,0,1) -> just nz
    // Shift to Q1.12 range
    s32 result = nz >> (16 - GTE_VECTOR_SHIFT); // from Q16.16 to Q1.12
    
    ctx->ir0 = result;
    ctx->ir1 = 0;
    ctx->ir2 = 0;
    ctx->ir3 = 0;
    
    return result;
}

// DPCS - Depth Cue (compute depth-based color fade)
u32 gte_dpcs(GteContext* ctx, s32 z, s32 far_color) {
    if (!ctx) return 0;
    
    // DPCS computes: (z * far_color >> 12) with clamping
    // This is used for depth cueing / fog
    s64 result = ((s64)z * (s64)far_color) >> GTE_VECTOR_SHIFT;
    result = CLAMP(result, 0, 255);
    
    ctx->ir0 = (s32)result;
    ctx->ir1 = (s32)result;
    ctx->ir2 = (s32)result;
    ctx->ir3 = (s32)result;
    
    return (u32)result;
}

// INTPL - Interpolate (between two colors based on depth)
u32 gte_intpl(GteContext* ctx, s32 z, u32 color0, u32 color1) {
    if (!ctx) return color0;
    
    // z is in Q1.12 fixed point, normalize to 0-1 range
    f32 t = gte_vec_to_float(z);
    t = CLAMP(t, 0.0f, 1.0f);
    
    // Extract RGBA components
    u8 r0 = color0 & 0xFF; u8 g0 = (color0 >> 8) & 0xFF; u8 b0 = (color0 >> 16) & 0xFF; u8 a0 = (color0 >> 24) & 0xFF;
    u8 r1 = color1 & 0xFF; u8 g1 = (color1 >> 8) & 0xFF; u8 b1 = (color1 >> 16) & 0xFF; u8 a1 = (color1 >> 24) & 0xFF;
    
    u8 r = (u8)(r0 + (f32)(r1 - r0) * t);
    u8 g = (u8)(g0 + (f32)(g1 - g0) * t);
    u8 b = (u8)(b0 + (f32)(b1 - b0) * t);
    u8 a = (u8)(a0 + (f32)(a1 - a0) * t);
    
    u32 result = (a << 24) | (b << 16) | (g << 8) | r;
    ctx->ir0 = (s32)result;
    return result;
}

// MVMVA - Matrix Vector Multiply with Addition (full transform + translation)
void gte_mvmva(GteContext* ctx, const SVec3* v_in, SVec3* v_out) {
    if (!ctx || !v_in || !v_out) return;
    
    s32 x = v_in->x, y = v_in->y, z = v_in->z;
    s32* m = ctx->rotation[0];
    
    // m * v + translation
    s64 out_x = (s64)m[0] * x + (s64)m[1] * y + (s64)m[2] * z + ((s64)ctx->translation[0] << GTE_VECTOR_SHIFT);
    s64 out_y = (s64)m[3] * x + (s64)m[4] * y + (s64)m[5] * z + ((s64)ctx->translation[1] << GTE_VECTOR_SHIFT);
    s64 out_z = (s64)m[6] * x + (s64)m[7] * y + (s64)m[8] * z + ((s64)ctx->translation[2] << GTE_VECTOR_SHIFT);
    
    out_x >>= GTE_VECTOR_SHIFT;
    out_y >>= GTE_VECTOR_SHIFT;
    out_z >>= GTE_VECTOR_SHIFT;
    
    v_out->x = (s16)CLAMP(out_x, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    v_out->y = (s16)CLAMP(out_y, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    v_out->z = (s16)CLAMP(out_z, GTE_VECTOR_MIN, GTE_VECTOR_MAX);
    
    ctx->ir0 = out_x;
    ctx->ir1 = out_y;
    ctx->ir2 = out_z;
    ctx->ir3 = 0;
}

// ============================================
// 3D Projection (beyond raw GTE, for rendering)
// ============================================

// Project a 3D point to 2D screen coordinates
bool gte_project(GteContext* ctx, const SVec3* v3d, s16* sx, s16* sy, u32* otz) {
    if (!ctx || !v3d || !sx || !sy || !otz) return false;
    
    // PS1 projection: sx = vx * proj_center / vz + hcenter
    //               sy = vy * proj_center / vz + vcenter
    // Where proj_center is typically ~512 for 320x240
    
    const s32 PROJ_CENTER = 512 << GTE_VECTOR_SHIFT;
    const s32 HCENTER = 160 << GTE_VECTOR_SHIFT;  // 320/2
    const s32 VCENTER = 120 << GTE_VECTOR_SHIFT;  // 240/2
    
    s32 vz = v3d->z;
    if (vz <= 0) return false;  // Behind camera
    
    // Perspective divide
    s64 sx_fixed = ((s64)v3d->x * PROJ_CENTER) / vz;
    s64 sy_fixed = ((s64)v3d->y * PROJ_CENTER) / vz;
    
    *sx = (s16)((sx_fixed + HCENTER) >> GTE_VECTOR_SHIFT);
    *sy = (s16)((sy_fixed + VCENTER) >> GTE_VECTOR_SHIFT);
    
    // Ordering table Z (for depth sorting)
    *otz = (u32)CLAMP(vz >> 4, 0, 0xFFFF);
    
    return true;
}