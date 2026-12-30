#include "ps1_subpixel.h"
#include "ps1_game.h"
#include <math.h>
#include <stdlib.h>

typedef struct { uint32_t rounded; ps1_precise_t at; } vertex_t;        /* depth 0: empty */

#define WORDS ((PS1_GUEST_MEMORY_SIZE + PS1_EXPANSION_SIZE) / 4u)

bool ps1_subpixel_on = false;
static vertex_t *g_sets, *g_memory;             /* RAM, scratchpad, expansion: one entry per word */
static vertex_t  g_register[32], g_queue[3];    /* CPU; SXY0-SXY2 */

void ps1_subpixel_enable(bool on) {
    if (on && !g_sets) g_sets = calloc(2u * WORDS, sizeof(vertex_t));
    g_memory = g_sets;
    ps1_subpixel_on = on && g_sets;
}

void ps1_subpixel_select(int set) { if (g_sets) g_memory = g_sets + (set ? WORDS : 0u); }

static vertex_t *entry(uint32_t addr) {
    const uint32_t p = addr & 0x1FFFFFFFu;
    if (p < 0x200000u) return &g_memory[p / 4u];
    if (p >= 0x1F800000u && p < 0x1F800400u) return &g_memory[(0x200000u + (p & 0x3FFu)) / 4u];
    if (p - PS1_EXPANSION < PS1_EXPANSION_SIZE) return &g_memory[(PS1_GUEST_MEMORY_SIZE + p - PS1_EXPANSION) / 4u];
    return NULL;
}

static bool holds(const vertex_t *v, uint32_t value) { return v && v->at.z > 0.0f && v->rounded == value; }

void ps1_subpixel_projected(uint32_t rounded, double x, double y, double depth) {
    g_queue[0] = g_queue[1];
    g_queue[1] = g_queue[2];
    g_queue[2] = (vertex_t){ rounded, { (float)x, (float)y, (float)depth } };
}

int ps1_subpixel_area(const uint32_t rounded[3]) {
    for (int i = 0; i < 3; i++) if (!holds(&g_queue[i], rounded[i])) return 0;
    const ps1_precise_t *a = &g_queue[0].at, *b = &g_queue[1].at, *c = &g_queue[2].at;
    const float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    return area > 0.0f ? 1 : area < 0.0f ? -1 : 0;
}

void ps1_subpixel_load(uint32_t reg, uint32_t addr, uint32_t value) {
    const vertex_t *v = entry(addr);
    if (holds(v, value)) g_register[reg] = *v;
}

void ps1_subpixel_store(uint32_t reg, uint32_t addr, uint32_t value) {
    if (!holds(&g_register[reg], value)) return;
    vertex_t *v = entry(addr);
    if (v) *v = g_register[reg];
}

/* SXYP (15) reads as SXY2 and, when written, pushes the queue. */
void ps1_subpixel_from_gte(uint32_t reg, uint32_t gte, uint32_t value) {
    if (gte < 12u || gte > 15u) return;
    const vertex_t *v = &g_queue[gte == 15u ? 2 : gte - 12u];
    if (holds(v, value)) g_register[reg] = *v;
}

void ps1_subpixel_to_gte(uint32_t reg, uint32_t gte, uint32_t value) {
    if (gte < 12u || gte > 15u) return;
    if (gte == 15u) { g_queue[0] = g_queue[1]; g_queue[1] = g_queue[2]; }
    vertex_t *v = &g_queue[gte == 15u ? 2 : gte - 12u];
    if (holds(&g_register[reg], value)) *v = g_register[reg];
    else v->at.z = 0.0f;
}

void ps1_subpixel_store_gte(uint32_t gte, uint32_t addr, uint32_t value) {
    if (gte < 12u || gte > 15u) return;
    const vertex_t *from = &g_queue[gte == 15u ? 2 : gte - 12u];
    vertex_t *v = entry(addr);
    if (v && holds(from, value)) *v = *from;
}

const ps1_precise_t *ps1_subpixel_find(uint32_t addr, uint32_t value) {
    const vertex_t *v = entry(addr);
    return holds(v, value) ? &v->at : NULL;
}

/* ----------------------------------------------------------------- sprites -- */

static double g_sprite_x, g_sprite_y;           /* what the position of the sprite lost */

static int32_t rd32(uint32_t a) { return (int32_t)ps1_mem_read32(NULL, a); }
static int32_t rd16(uint32_t a) { return (int16_t)ps1_mem_read16(NULL, a); }
static int32_t rd8(uint32_t a) { return (int8_t)ps1_mem_read8(NULL, a); }

void ps1_subpixel_sprite_done(void) { g_sprite_x = g_sprite_y = 0.0; }

void ps1_subpixel_sprite_at(uint32_t position, uint32_t view) {
    ps1_subpixel_sprite_done();
    const double z = (double)rd32(position + 8u) + rd32(view), focal = rd32(view + 4u);
    if (!ps1_subpixel_on || z < 1.0) return;
    const double x = rd32(position) * focal / z, y = rd32(position + 4u) * focal / z;
    g_sprite_x = x - trunc(x);
    g_sprite_y = y - trunc(y);
}

static void turn(double *x, double *y, int32_t angle) {
    if (!angle) return;
    const double a = angle * (6.283185307179586 / 4096.0), c = cos(a), s = sin(a), t = *x;
    *x = t * c - *y * s;
    *y = t * s + *y * c;
}

/* The same steps as the game, for the four corners. */
void ps1_subpixel_sprite(uint32_t packet, uint32_t part, uint32_t sprite, uint32_t how) {
    enum { PIVOT = 0x8800, SCALED = 0x8000, FLIP_X = 0x4000, FLIP_Y = 0x2000, MIRROR_X = 0x800000, MIRROR_Y = 0x400000 };
    if (!ps1_subpixel_on || ps1_game_state() != GAME_STATE_RACE) return;
    const uint32_t own = ps1_mem_read16(NULL, part + 4u), flags = (own & (uint32_t)rd32(sprite + 24u)) | (uint32_t)rd32(sprite + 20u);
    const int32_t pivot_x = own & PIVOT ? rd8(part + 10u) : 0, pivot_y = own & PIVOT ? rd8(part + 11u) : 0;
    const double width = ps1_mem_read8(NULL, part + 9u), height = ps1_mem_read8(NULL, part + 8u);
    vertex_t corner[4];
    for (uint32_t i = 0; i < 4u; i++) {
        double x = rd8(part + 1u) - pivot_x + (i & 1u ? width : 0.0), y = rd8(part) - pivot_y + (i & 2u ? height : 0.0);
        if (flags & SCALED) {
            x *= rd16(part + 14u) / 4096.0;
            y *= rd16(part + 16u) / 4096.0;
        } else {
            if (flags & FLIP_X) x = -x;
            if (flags & FLIP_Y) y = -y;
        }
        if (own & PIVOT) turn(&x, &y, rd16(part + 12u));
        x += pivot_x + rd16(sprite + 48u);
        y += pivot_y + rd16(sprite + 50u);
        if (flags & MIRROR_X) x = -x;
        if (flags & MIRROR_Y) y = -y;
        x *= rd32(how) / 4096.0;
        y *= rd32(how + 4u) / 4096.0;
        turn(&x, &y, rd16(how + 12u));
        x += rd16(how + 8u) + g_sprite_x;
        y += rd16(how + 10u) + g_sprite_y;
        const uint32_t word = (uint32_t)rd32(packet + 8u + i * 8u);
        if (fabs(x - (int16_t)word) > PS1_SPRITE_ROUNDING || fabs(y - (int16_t)(word >> 16)) > PS1_SPRITE_ROUNDING) return;
        corner[i] = (vertex_t){ word, { (float)x, (float)y, 1.0f } };
    }
    for (uint32_t i = 0; i < 4u; i++) {
        vertex_t *v = entry(packet + 8u + i * 8u);
        if (v) *v = corner[i];
    }
}
