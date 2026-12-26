#include "ps1_fps60.h"
#include "ps1_draw_distance.h"
#include "ps1_graphics_menu.h"
#include "ps1_menu60.h"
#include "ps1_subpixel.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include "ps1_widescreen.h"
#include <stdlib.h>
#include <string.h>

extern bool frame_pacer_behind(void);
extern void recomp_dispatch_c(uint8_t *rdram, recomp_context_t *ctx, uint32_t addr);

/* Everything the guest can see: main RAM followed by the scratchpad. */
typedef struct { uint8_t mem[PS1_GUEST_MEMORY_SIZE]; } state_t;

static bool     g_enabled = false;
static state_t *g_before, *g_now, *g_prev;      /* this step before and after drawing, last step after it */
static uint64_t g_prev_time = 0;                /* guest time of g_prev, 0 = none */

void ps1_fps60_enable(bool on) {
    if (on && !g_before) g_before = malloc(sizeof(state_t));
    if (on && !g_now) g_now = malloc(sizeof(state_t));
    if (on && !g_prev) g_prev = malloc(sizeof(state_t));
    g_enabled = on && g_before && g_now && g_prev;
    g_prev_time = 0;
    ps1_menu60_enable(on);
}

/* ---------------------------------------------------- addresses of the game */

enum {
    FN_SELECT_LAYER = 0x8002160C,               /* (view index): ordering table to fill */
    FN_SET_CAMERA   = 0x80028104,               /* (view) */
    FN_DRAW_SPRITES = 0x8002A240,               /* (list, view) */
    FN_DRAW_WORLD   = 0x8003F1F0,               /* (racer + 0xA0) */

    RACERS_PTR   = 0x8007B040, RACER_SIZE = 0x2C4,
    LIST_MAIN    = 0x8008CBE8,                  /* { count, -, pointer to the array } */
    LIST_EXTRA   = 0x8008CBD8, LIST_EXTRA_ON = 0x8007B01C,
    VIEW_COUNT   = 0x8007AEB4,
    VIEWS        = 0x8008CBF8, VIEW_SIZE = 0x110,
    CAMERA_PTRS  = 0x8007B030,                  /* one per view */
    VIEW_RACER   = 0x800B21FC, VIEW_RACER_STEP = 0x38,  /* byte: index of the racer followed */
    SECTOR_TABLE = 0x80148008, SECTORS = 64 * 64,       /* lists of static objects */
    NODE_LIST    = 0x80148018,                  /* trees of moving objects */

    BUILD_INDEX  = 0x8007AF8C,                  /* buffer being filled, 0 or 1 */
    UPLOAD_COUNT = 0x8007AF88, UPLOADS = 0x8008BB10,    /* textures: x, y, w, h (halfwords), pointer */
    LAYER_COUNT  = 0x8007AF84,
    LAYER_RECTS  = 0x8008BB00,                  /* x, y, w, h (halfwords) */
    BUFFER_SIZE  = 0x80B8,                      /* the two copies of what follows are this far apart */
    DRAW_ENV     = 0x8007B990,                  /* DRAWENV; its GP0 packet is at +0x1C */
    OT_MAIN_LAST = 0x8007F9FC, OT_MAIN_SIZE = 0x4000,
    OT_LAYER     = 0x80083A00,                  /* per layer: over the scene, then under it */
    OT_TOP       = 0x80083A10, OT_BOTTOM = 0x80083A14
};

/* ------------------------------------------------------------- guest memory */

static uint32_t rd32(const state_t *s, uint32_t a) {
    uint32_t v;
    memcpy(&v, &s->mem[a & 0x1FFFFCu], 4);
    return v;
}
static int32_t rd16(const state_t *s, uint32_t a) {
    int16_t v;
    memcpy(&v, &s->mem[a & 0x1FFFFEu], 2);
    return v;
}
static bool is_ram(uint32_t a) { return (a & 0xFFE00003u) == 0x80000000u && a >= 0x80010000u; }

/* Halfway between a and b on a circle of the given size, a power of two. */
static int32_t half_turn(int32_t a, int32_t b, int32_t circle) {
    const int32_t d = ((b - a + circle / 2) & (circle - 1)) - circle / 2;
    return b - d / 2;
}
static int32_t turn(int32_t a, int32_t b, int32_t circle) {
    return abs(((b - a + circle / 2) & (circle - 1)) - circle / 2);
}

/* Moves n words of guest memory halfway back to the previous step. */
static void halve32(uint32_t a, int n) {
    for (int i = 0; i < n; i++, a += 4u) {
        const int32_t p = (int32_t)rd32(g_prev, a), c = (int32_t)rd32(g_now, a);
        ps1_mem_write32(NULL, a, (uint32_t)(c - (c - p) / 2));
    }
}
static int32_t farthest32(uint32_t a, int n) {
    int32_t far = 0;
    for (int i = 0; i < n; i++, a += 4u) {
        const int64_t d = llabs((int64_t)(int32_t)rd32(g_now, a) - (int32_t)rd32(g_prev, a));
        if (d > far) far = d > INT32_MAX ? INT32_MAX : (int32_t)d;
    }
    return far;
}

/* ------------------------------------------------------------ interpolation */

/* In one step a racer moves by 250 units at most. More than this is a jump: a
 * camera cut, a respawn, or memory reused for something else. */
#define MAX_MOVE 1024

#define ANGLE_CIRCLE (4096 << 8)                /* camera angles have 8 bits of fraction */

static bool view_is_continuous(uint32_t v) {
    if (farthest32(v + 0x10, 3) > MAX_MOVE) return false;
    for (uint32_t a = 0x78; a <= 0x80; a += 4u)
        if (turn((int32_t)rd32(g_prev, v + a), (int32_t)rd32(g_now, v + a), ANGLE_CIRCLE) > ANGLE_CIRCLE / 12) return false;
    return true;
}

static void interpolate_view(uint32_t v, uint32_t camera) {
    for (uint32_t a = 0; a < VIEW_SIZE; a += 4u) ps1_mem_write32(NULL, v + a, rd32(g_now, v + a));
    halve32(v + 0x10, 3);                       /* position */
    halve32(v + 0xC0, 1);                       /* distance */
    halve32(v + 0xF0, 2);                       /* center of the projection */
    for (uint32_t a = 0x78; a <= 0x80; a += 4u)
        ps1_mem_write32(NULL, v + a, (uint32_t)half_turn((int32_t)rd32(g_prev, v + a), (int32_t)rd32(g_now, v + a), ANGLE_CIRCLE));
    /* Drawing consumes the request for a flash: take it from before that. */
    const uint32_t flash = (uint32_t)(rd16(g_before, v + 0xFA) | rd16(g_before, camera)) & 0x20u;
    ps1_mem_write16(NULL, v + 0xFA, (uint16_t)((uint32_t)rd16(g_now, v + 0xFA) | flash));
}

/* Sprites of the scene: racers, items, smoke, magic. The others in the lists are
 * the HUD, which stays as it is. */
static void interpolate_sprites(uint32_t list) {
    const uint32_t count = rd32(g_now, list), array = rd32(g_now, list + 8u);
    if (!is_ram(array) || count > 4096u) return;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t o = rd32(g_now, array + i * 4u);
        if (!is_ram(o) || !(rd32(g_now, o) & rd32(g_prev, o) & 2u)) continue;   /* drawn in both steps */
        const uint32_t draw = rd32(g_now, o + 8u);
        if (draw != rd32(g_prev, o + 8u)) continue;
        if (draw != 0x80029C1Cu && draw != 0x8002C9D4u && draw != 0x800AECB8u) continue;
        if (farthest32(o + 0x70, 3) > MAX_MOVE) continue;
        halve32(o + 0x70, 3);                   /* position */
        halve32(o + 0x1C, 2);                   /* offset */
        halve32(o + 0x80, 2);                   /* scale */
        if (draw == 0x8002C9D4u)
            ps1_mem_write16(NULL, o + 0x124, (uint16_t)half_turn(rd16(g_prev, o + 0x124), rd16(g_now, o + 0x124), 4096));
    }
}

/* Object of the map: flags, 3x3 rotation of halfwords, translation of words. */
static void interpolate_object(uint32_t o) {
    if (!is_ram(o) || !memcmp(&g_prev->mem[(o + 4u) & 0x1FFFFCu], &g_now->mem[(o + 4u) & 0x1FFFFCu], 32)) return;
    if (((rd32(g_prev, o) ^ rd32(g_now, o)) & 8u) || rd32(g_prev, o + 0x24) != rd32(g_now, o + 0x24)) return;
    if (farthest32(o + 0x18, 3) > MAX_MOVE) return;
    for (uint32_t a = 4; a < 0x16; a += 2u) if (abs(rd16(g_now, o + a) - rd16(g_prev, o + a)) > 0x800) return;
    for (uint32_t a = 4; a < 0x16; a += 2u) {
        const int32_t p = rd16(g_prev, o + a), c = rd16(g_now, o + a);
        ps1_mem_write16(NULL, o + a, (uint16_t)(c - (c - p) / 2));
    }
    halve32(o + 0x18, 3);
}

static void interpolate_nodes(uint32_t node, int depth) {
    for (int n = 0; is_ram(node) && depth < 16 && n < 1024; n++, node = rd32(g_now, node + 4u)) {
        interpolate_object(rd32(g_now, node));
        interpolate_nodes(rd32(g_now, node + 8u), depth + 1);
    }
}

static void interpolate_map(void) {
    const uint32_t table = rd32(g_now, SECTOR_TABLE), nodes = rd32(g_now, NODE_LIST);
    for (uint32_t i = 0; is_ram(table) && i < SECTORS; i++)
        for (uint32_t p = rd32(g_now, table + i * 4u), o; is_ram(p) && (o = rd32(g_now, p)) != 0; p += 4u)
            interpolate_object(o);
    for (uint32_t p = nodes, o; is_ram(p) && (o = rd32(g_now, p)) != 0; p += 4u) interpolate_nodes(o, 0);
}

/* ----------------------------------------------------------------- drawing */

static void call(uint8_t *rdram, recomp_context_t *ctx, uint32_t fn, uint32_t a0, uint32_t a1) {
    ctx->r4 = a0;
    ctx->r5 = a1;
    recomp_dispatch_c(rdram, ctx, fn);
}

static void draw_views(uint8_t *rdram, recomp_context_t *ctx, uint32_t views) {
    for (uint32_t i = 0; i < views; i++) {
        const uint32_t view = VIEWS + i * VIEW_SIZE;
        call(rdram, ctx, FN_SELECT_LAYER, i, 0);
        call(rdram, ctx, FN_SET_CAMERA, view, 0);
        if (i == 0) ps1_pause_menu_draw(rdram, ctx);
        call(rdram, ctx, FN_DRAW_SPRITES, LIST_MAIN, view);
        if ((rd32(g_now, LIST_EXTRA_ON) & 0xFFu) == 1u) call(rdram, ctx, FN_DRAW_SPRITES, LIST_EXTRA, view);
        const uint32_t racer = g_now->mem[(VIEW_RACER + i * VIEW_RACER_STEP) & 0x1FFFFFu];
        call(rdram, ctx, FN_DRAW_WORLD, rd32(g_now, RACERS_PTR) + racer * RACER_SIZE + 0xA0u, 0);
    }
}

static void send_table(uint32_t p) {
    for (int guard = 0; guard < 0x10000; guard++) {
        p &= 0x7FFFFCu;
        const uint32_t tag = ps1_mem_read32(NULL, 0x80000000u | p);
        for (uint32_t i = 1; i <= tag >> 24; i++) ps1_gpu_gp0_write_from(p + i * 4u, ps1_mem_read32(NULL, 0x80000000u | (p + i * 4u)));
        p = tag & 0xFFFFFFu;
        if (p & 0x800000u) return;
    }
}

static void send_area(int32_t x, int32_t y, int32_t w, int32_t h) {
    ps1_gpu_gp0_write(0xE3000000u | (uint32_t)(y & 0x3FF) << 10 | (uint32_t)(x & 0x3FF));
    ps1_gpu_gp0_write(0xE4000000u | (uint32_t)((y + h - 1) & 0x3FF) << 10 | (uint32_t)((x + w - 1) & 0x3FF));
}

static void send_upload(uint32_t u) {
    const uint32_t size = rd32(g_now, u + 4u), data = rd32(g_now, u + 8u);
    const uint32_t words = ((size & 0xFFFFu) * (size >> 16) + 1u) / 2u;
    if (!is_ram(data) || !words || words > 0x20000u) return;
    ps1_gpu_gp0_write(0xA0000000u);
    ps1_gpu_gp0_write(rd32(g_now, u));
    ps1_gpu_gp0_write(size);
    for (uint32_t i = 0; i < words; i++) ps1_gpu_gp0_write(rd32(g_now, data + i * 4u));
}

/* Everything that func_80020CA0 sends to the GPU at the end of a step. */
static void send_frame(void) {
    const uint32_t b = rd32(g_now, BUILD_INDEX) & 1u, base = b * BUFFER_SIZE;
    const uint32_t env = DRAW_ENV + (b ^ 1u) * BUFFER_SIZE;
    const int32_t x = rd16(g_now, env), y = rd16(g_now, env + 2u), w = rd16(g_now, env + 4u), h = rd16(g_now, env + 6u);
    const uint32_t layers = rd32(g_now, LAYER_COUNT);

    for (uint32_t i = 1; i <= rd32(g_now, env + 0x1C) >> 24; i++) ps1_gpu_gp0_write(rd32(g_now, env + 0x1C + i * 4u));
    for (uint32_t i = 0; i < rd32(g_now, UPLOAD_COUNT) && i < 64u; i++) send_upload(UPLOADS + i * 12u);
    send_table(OT_BOTTOM + base);
    for (uint32_t i = 0; i < layers && i < 2u; i++) {
        const uint32_t r = LAYER_RECTS + i * 8u;
        send_area(x + rd16(g_now, r), y + rd16(g_now, r + 2u), rd16(g_now, r + 4u), rd16(g_now, r + 6u));
        send_table(OT_LAYER + base + i * 8u + 4u);
        send_table(OT_MAIN_LAST + base + i * OT_MAIN_SIZE);
        send_table(OT_LAYER + base + i * 8u);
    }
    send_area(x, y, w, h);
    send_table(OT_TOP + base);
}

/* ------------------------------------------------------------------- hooks */

void ps1_fps60_before_draw(uint8_t *rdram, void *ctx) {
    (void)ctx;
    ps1_gpu_present_in_time();
    if (g_enabled) memcpy(g_before, rdram, sizeof(state_t));
}

void ps1_fps60_after_draw(uint8_t *rdram, void *context) {
    ps1_gpu_present_in_time();
    if (!g_enabled) return;
    recomp_context_t *ctx = context;
    memcpy(g_now, rdram, sizeof(state_t));

    const uint32_t views = rd32(g_now, VIEW_COUNT);
    bool ok = !frame_pacer_behind() && g_prev_time && ps1_hw_now() - g_prev_time < PS1_CPU_HZ / 12u && views >= 1u && views <= 2u &&
              rd32(g_prev, VIEW_COUNT) == views;
    for (uint32_t i = 0; ok && i < views; i++) ok = view_is_continuous(VIEWS + i * VIEW_SIZE);

    if (ok) {
        const recomp_context_t saved = *ctx;
        ps1_hw_freeze(true);
        ps1_subpixel_select(1);
        memcpy(rdram, g_before, sizeof(state_t));
        for (uint32_t i = 0; i < views; i++) interpolate_view(VIEWS + i * VIEW_SIZE, rd32(g_before, CAMERA_PTRS + i * 4u));
        interpolate_sprites(LIST_MAIN);
        interpolate_sprites(LIST_EXTRA);
        interpolate_map();
        ps1_draw_distance_frame(2);
        ps1_gpu_sprites_clear(true);
        draw_views(rdram, ctx, views);
        ps1_gpu_extra_begin();
        send_frame();
        ps1_gpu_extra_end();
        memcpy(rdram, g_now, sizeof(state_t));
        ps1_gpu_sprites_main();
        *ctx = saved;
        ps1_subpixel_select(0);
        ps1_hw_freeze(false);
    }
    state_t *t = g_prev;
    g_prev = g_now;
    g_now = t;
    g_prev_time = ps1_hw_now();
}
