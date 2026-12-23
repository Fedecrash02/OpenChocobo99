#pragma once

#include "../core/types.h"

// PS1 GTE (Geometry Transformation Engine) emulation
// Provides fixed-point 3D math matching PS1 hardware behavior

typedef struct {
    // Rotation matrix (Q2.30 fixed point)
    s32 rotation[3][3];
    
    // Translation vector (Q1.12 fixed point)
    s32 translation[3];
    
    // Light vectors (Q1.12 fixed point)
    s32 light[3][3];
    
    // Background/far color
    u8 far_color[3];
    
    // Background center
    s16 background_center[2];
    
    // MAC (multiply-accumulate) registers
    s32 ir0, ir1, ir2, ir3;
} GteContext;

// Initialize GTE context with defaults
void gte_init(GteContext* ctx);

// Set rotation matrix
void gte_set_rotation(GteContext* ctx, const Mat4* rot);

// Set translation vector
void gte_set_translation(GteContext* ctx, const Vec3* trans);

// Set light vector (index 0-2)
void gte_set_light(GteContext* ctx, u8 index, const Vec3* vec);

// Set background color
void gte_set_far_color(GteContext* ctx, u8 r, u8 g, u8 b);

// Set background center
void gte_set_background_center(GteContext* ctx, s16 x, s16 y);

// RTPS: Rotate vector by rotation matrix
void gte_rtps(GteContext* ctx, const SVec3* v_in, SVec3* v_out);

// NCLIP: Normal clip (backface culling, returns plane normal dot view)
s32 gte_nclip(GteContext* ctx, const SVec3* v0, const SVec3* v1, const SVec3* v2);

// DPCS: Depth cue (fog/depth-based color)
u32 gte_dpcs(GteContext* ctx, s32 z, s32 far_color);

// INTPL: Interpolate between two colors based on depth factor
u32 gte_intpl(GteContext* ctx, s32 z, u32 color0, u32 color1);

// MVMVA: Matrix vector multiply with addition (full transform)
void gte_mvmva(GteContext* ctx, const SVec3* v_in, SVec3* v_out);

// Project 3D point to 2D screen (perspective divide)
bool gte_project(GteContext* ctx, const SVec3* v3d, s16* sx, s16* sy, u32* otz);