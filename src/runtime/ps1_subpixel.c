#include "ps1_subpixel.h"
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
