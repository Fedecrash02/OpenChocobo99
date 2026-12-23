#include "ps1_draw_distance.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include <stdlib.h>
#include <string.h>

#define SPRITES_FARTHEST 30000

/* Depths up to LINEAR stay as they are; the rest, up to 65535, is squeezed in what
 * remains of the 32767 that the ordering table covers. */
#define LINEAR 20000
#define SQUEEZE 0.28

/* Room in each buffer; LARGEST_OBJECT is kept free, because the renderer does not check. */
#define BUFFER_SIZE    (PS1_EXPANSION_SIZE / 3u)
#define LARGEST_OBJECT 0x10000u

enum { PRIMITIVE_PTR = 0x8007AF94,
       SECTOR_TABLE = 0x80148008, SECTORS = 64 * 64,
       LIST = 0x80007000, LIST_MAX = 2048 };    /* kernel RAM that nobody uses */

static bool     g_enabled = false;
static bool     g_far;                          /* the current object is beyond the distance of the table */
static bool     g_extra, g_was_frozen;
static uint32_t g_buffer, g_next;               /* first and next free address */
static uint32_t g_game_next;                    /* the same, of the game, while g_extra */
static uint32_t g_first_extra;                  /* in LIST: the sectors that are ours start here */
static bool     g_free;                         /* the clock is stopped for them */

void ps1_draw_distance_enable(bool on) { g_enabled = on; }

void ps1_draw_distance_frame(uint32_t buffer) {
    g_buffer = g_next = 0x80000000u + PS1_EXPANSION + buffer * BUFFER_SIZE;
}

static int32_t squeeze(int32_t z) { return z <= LINEAR ? z : LINEAR + (int32_t)((z - LINEAR) * SQUEEZE); }

/* ----------------------------------------------------------------- sectors -- */

static int32_t g_here;
static int32_t distance_to_here(int32_t i) {
    const int32_t dx = i % 64 - g_here % 64, dy = i / 64 - g_here / 64;
    return dx * dx + dy * dy;
}
static int by_distance(const void *a, const void *b) {
    return distance_to_here(*(const int32_t *)a) - distance_to_here(*(const int32_t *)b);
}

uint32_t ps1_draw_distance_sectors(uint32_t list, uint32_t here) {
    g_first_extra = 0;
    if (!g_enabled) return list;
    const uint32_t map = ps1_mem_read32(NULL, SECTOR_TABLE);
    static uint8_t listed[SECTORS];
    static int32_t others[SECTORS];
    memset(listed, 0, sizeof(listed));
    g_here = (int32_t)(here - map) / 4;
    uint32_t n = 0, count = 0;
    for (uint32_t v; (v = ps1_mem_read32(NULL, list)) != 0 && n < LIST_MAX - 1u; list += 4u) {
        const int32_t i = g_here + (int32_t)v;
        if (i >= 0 && i < SECTORS) listed[i] = 1;
        ps1_mem_write32(NULL, LIST + n++ * 4u, v);
    }
    g_first_extra = LIST + n * 4u;
    for (int32_t i = 0; i < SECTORS; i++)
        if (!listed[i] && i != g_here && ps1_mem_read32(NULL, map + (uint32_t)i * 4u)) others[count++] = i;
    qsort(others, count, sizeof(others[0]), by_distance);
    for (uint32_t i = 0; i < count && n < LIST_MAX - 1u; i++) ps1_mem_write32(NULL, LIST + n++ * 4u, (uint32_t)(others[i] - g_here));
    ps1_mem_write32(NULL, LIST + n * 4u, 0);            /* the sector of the camera, as in the lists of the game */
    return LIST;
}

void ps1_draw_distance_sector(uint32_t entry) {
    if (!g_first_extra) return;
    const bool ours = entry >= g_first_extra && ps1_mem_read32(NULL, entry) != 0;
    if (ours == g_free) return;
    static bool was_frozen = false;
    if (ours) was_frozen = ps1_hw_freeze(true);
    else ps1_hw_freeze(was_frozen);
    g_free = ours;
}

/* ----------------------------------------------------------------- objects -- */

void ps1_draw_distance_center(uint32_t center, const uint32_t *exact) {
    if (!g_enabled) return;
    const int32_t z = (int32_t)exact[2];
    /* The tests on the frustum multiply by z in 32 bits. */
    const double k = z > LINEAR ? (double)LINEAR / z : 1.0;
    for (uint32_t i = 0; i < 3; i++) ps1_mem_write32(NULL, center + i * 4u, (uint32_t)(int32_t)((int32_t)exact[i] * k));
}

void ps1_draw_distance_test(uint32_t delta, uint32_t squares) {
    if (!g_enabled) return;
    const int64_t x = (int32_t)ps1_mem_read32(NULL, delta), limit = (int32_t)ps1_mem_read32(NULL, delta + 4u),
                  z = (int32_t)ps1_mem_read32(NULL, delta + 8u);
    g_far = x * x + z * z > limit * limit;
    const bool draw = !(g_far || g_free) || g_next - g_buffer < BUFFER_SIZE - LARGEST_OBJECT;
    ps1_mem_write32(NULL, squares, draw ? 0u : 0x7FFFFFFFu);
    ps1_mem_write32(NULL, squares + 4u, 0);
    ps1_mem_write32(NULL, squares + 8u, 0);
}

void ps1_draw_distance_begin(void) {
    g_extra = g_enabled && (g_far || g_free);
    if (!g_extra) return;
    g_was_frozen = ps1_hw_freeze(true);
    g_game_next = ps1_mem_read32(NULL, PRIMITIVE_PTR);
    ps1_mem_write32(NULL, PRIMITIVE_PTR, g_next);
}

void ps1_draw_distance_end(void) {
    if (!g_extra) return;
    ps1_hw_freeze(g_was_frozen);
    g_next = ps1_mem_read32(NULL, PRIMITIVE_PTR);
    ps1_mem_write32(NULL, PRIMITIVE_PTR, g_game_next);
    g_extra = false;
}

/* ---------------------------------------------------------------- renderer -- */

enum { RT = 0, TR = 5 };                        /* rotation: 9 halfwords; translation: 3 words */
static uint32_t g_matrix[8];
static bool     g_shrunk = false;

void ps1_draw_distance_shrink(uint32_t *c) {
    const int32_t z = (int32_t)c[TR + 2];
    g_shrunk = g_enabled && z > LINEAR;
    if (!g_shrunk) return;
    const double k = (double)squeeze(z) / z;
    memcpy(g_matrix, c, sizeof(g_matrix));
    for (int i = 0; i < 9; i++) {
        const int shift = i & 1 ? 16 : 0;
        const int16_t v = (int16_t)(g_matrix[RT + i / 2] >> shift);
        c[RT + i / 2] = (c[RT + i / 2] & ~(0xFFFFu << shift)) | (uint32_t)(uint16_t)(int16_t)(v * k) << shift;
    }
    for (int i = 0; i < 3; i++) c[TR + i] = (uint32_t)(int32_t)((int32_t)g_matrix[TR + i] * k);
}

void ps1_draw_distance_restore(uint32_t *c) {
    if (g_shrunk) memcpy(c, g_matrix, sizeof(g_matrix));
    g_shrunk = false;
}

int32_t ps1_draw_distance_sprites(void) { return g_enabled ? SPRITES_FARTHEST : PS1_SPRITE_DEPTH; }
int32_t ps1_draw_distance_depth(int32_t depth) { return g_enabled ? squeeze(depth) : depth; }
