#include "ps1_widescreen.h"
#include "ps1_draw_distance.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include "ps1_game.h"

int32_t ps1_wide_margin = 0;
static bool     g_wide_hud = true;
static uint64_t g_last_scene = 0;               /* guest time of the last 3D scene */
static uint64_t g_last_book = 0;                /* and of the last picture of the book of the story */

void ps1_widescreen_format(ps1_format_t format) {
    ps1_wide_margin = format == PS1_FORMAT_16_9 ? PS1_WIDE_MARGIN : format == PS1_FORMAT_16_10 ? PS1_WIDE_MARGIN_16_10 : 0;
}
double ps1_widescreen_aspect(void) {
    return ps1_wide_margin == PS1_WIDE_MARGIN ? 16.0 / 9.0 : ps1_wide_margin ? 16.0 / 10.0 : 4.0 / 3.0;
}
void ps1_widescreen_wide_hud(bool on) { g_wide_hud = on; }

bool ps1_widescreen_story(void) {
    const uint32_t state = ps1_game_state();
    return state == GAME_STATE_STORY || state == GAME_STATE_STORY_END;
}

/* A 3D scene sets up its clip window every frame; a few VBlanks without one mean
 * that something else is on screen. */
ps1_view_t ps1_widescreen_view(void) {
    if (!ps1_wide_margin) return PS1_VIEW_PLAIN;
    if (g_last_scene && ps1_hw_now() - g_last_scene < PS1_CPU_HZ / 10u) return PS1_VIEW_SCENE;
    const uint32_t state = ps1_game_state();
    if (ps1_widescreen_story())
        return g_last_book && ps1_hw_now() - g_last_book < PS1_CPU_HZ / 10u ? PS1_VIEW_SCENE : PS1_VIEW_MENU;
    return state == GAME_STATE_MENU || state == GAME_STATE_PICTURE || state == GAME_STATE_PICTURE_END
         ? PS1_VIEW_MENU : PS1_VIEW_PLAIN;
}

void ps1_widescreen_backdrop(int32_t x1, int32_t x2) { if (x1 == -1 && x2 == 321) g_last_book = ps1_hw_now(); }

/* Scratchpad, words with the coordinates in the upper half */
enum { CLIP_Y2 = 0x1F800284, CLIP_H = 0x1F800294, VIEW_TAN_Y = 0x1F8002A0,
       CLIP_X1 = 0x1F800288, CLIP_X2 = 0x1F80028C, CLIP_W = 0x1F800290,
       VIEW_H = 0x1F800298, VIEW_TAN_X = 0x1F80029C };     /* half width / H, 16 bits of fraction */

void ps1_widescreen_clip_window(void) {
    if (!ps1_wide_margin) return;
    const uint32_t m = (uint32_t)ps1_wide_margin << 16;
    const uint32_t w = ps1_mem_read32(NULL, CLIP_W) + 2u * m;
    const int32_t h = (int32_t)ps1_mem_read32(NULL, VIEW_H);
    ps1_mem_write32(NULL, CLIP_X1, ps1_mem_read32(NULL, CLIP_X1) - m);
    ps1_mem_write32(NULL, CLIP_X2, ps1_mem_read32(NULL, CLIP_X2) + m);
    ps1_mem_write32(NULL, CLIP_W, w);
    if (h > 0) ps1_mem_write32(NULL, VIEW_TAN_X, (w >> 1) / (uint32_t)h);
    const uint32_t y2 = ps1_mem_read32(NULL, CLIP_Y2), more = PS1_WIDE_BOTTOM << 16;
    if (y2 >> 16 == 239u - PS1_WIDE_BOTTOM) {
        ps1_mem_write32(NULL, CLIP_Y2, y2 + more);
        if (h > 0) ps1_mem_write32(NULL, VIEW_TAN_Y, ((ps1_mem_read32(NULL, CLIP_H) >> 1) + more) / (uint32_t)h);
    }
    g_last_scene = ps1_hw_now();
}

/* The game keeps 16 lists of map sectors, one per direction of the camera, made
 * for its own field of view: each is a table of offsets that ends with 0, the
 * sector of the camera. A wider view also needs the sectors that only the lists
 * of the two adjacent directions contain. The merged lists are built once, in
 * kernel RAM that neither the game nor the HLE kernel uses. */
enum { SECTOR_LISTS = 0x8006F514, MERGED_LISTS = 0x80002000, DIRECTIONS = 16, LIST_MAX = 256 };

uint32_t ps1_widescreen_sectors(uint32_t list) {
    static bool built = false;
    if (!ps1_wide_margin) return list;
    uint32_t dir = 0;
    while (dir < DIRECTIONS && ps1_mem_read32(NULL, SECTOR_LISTS + dir * 4u) != list) dir++;
    if (dir == DIRECTIONS) return list;
    for (uint32_t d = 0; !built && d < DIRECTIONS; d++) {
        const uint32_t out = MERGED_LISTS + d * LIST_MAX * 4u;
        uint32_t n = 0;
        for (int k = 0; k < 3; k++) {                   /* its own first: same drawing order */
            static const uint32_t turn[3] = { 0, 1, DIRECTIONS - 1 };
            uint32_t p = ps1_mem_read32(NULL, SECTOR_LISTS + (d + turn[k]) % DIRECTIONS * 4u);
            for (uint32_t v; (v = ps1_mem_read32(NULL, p)) != 0 && n < LIST_MAX - 1u; p += 4u) {
                uint32_t i = 0;
                while (i < n && ps1_mem_read32(NULL, out + i * 4u) != v) i++;
                if (i == n) ps1_mem_write32(NULL, out + n++ * 4u, v);
            }
        }
        ps1_mem_write32(NULL, out + n * 4u, 0);
    }
    built = true;
    return MERGED_LISTS + dir * LIST_MAX * 4u;
}

enum { SPRITE_VISIBLE = 0x200, SPRITE_OUTSIDE = 0x08000000,
       VIEW_FLAGS = 0xFA, VIEW_X = 0xFC, VIEW_W = 0x100, SPRITE_MARGIN = 64 };
static bool     g_extra_sprite = false;         /* the game would not draw it */
static uint16_t g_view_flags;

uint32_t ps1_widescreen_sprite_begin(uint32_t flags, int32_t x, int32_t depth, uint32_t view) {
    const int32_t x1 = (int16_t)ps1_mem_read16(NULL, view + VIEW_X), w = (int16_t)ps1_mem_read16(NULL, view + VIEW_W);
    const bool far_away = depth >= PS1_SPRITE_DEPTH;
    g_extra_sprite = far_away || x <= x1 - SPRITE_MARGIN || x >= x1 + w + SPRITE_MARGIN;
    if (!g_extra_sprite) return flags;
    g_view_flags = ps1_mem_read16(NULL, view + VIEW_FLAGS);     /* the sprite's callback may change them */
    return (flags & ~(uint32_t)SPRITE_VISIBLE) | (far_away ? 0u : SPRITE_OUTSIDE);
}

void ps1_widescreen_sprite_end(uint32_t view) {
    if (!g_extra_sprite) return;
    g_extra_sprite = false;
    ps1_mem_write16(NULL, view + VIEW_FLAGS, g_view_flags);
}

enum { HUD_WIDGETS = 0x8007B000, HUD_COUNT = 0x46, WIDGET_SIZE = 0x54, WIDGET_X = 0x1C,
       HUD_ONE_PLAYER = 0x80097E1C, HUD_TWO_PLAYERS = 0x80097E98 };
static bool g_hud_on = false;                   /* the array holds the HUD */

void ps1_widescreen_layout(uint32_t widgets, uint32_t layout) {
    if (widgets == ps1_mem_read32(NULL, HUD_WIDGETS))
        g_hud_on = layout == HUD_ONE_PLAYER || layout == HUD_TWO_PLAYERS;
}

/* Left: position, gauge, item. Right: times, laps, speed, map. In the middle, and
 * left there: order of the racers, player marks, lap times. */
int32_t ps1_widescreen_widget(uint32_t widget) {
    if (!ps1_wide_margin || !g_wide_hud || !g_hud_on) return 0;
    if (widget - ps1_mem_read32(NULL, HUD_WIDGETS) >= HUD_COUNT * WIDGET_SIZE) return 0;
    const int32_t x = (int32_t)ps1_mem_read32(NULL, widget + WIDGET_X) >> 8;
    return (x < 80 ? -ps1_wide_margin : x >= 232 ? ps1_wide_margin : 0) * 256;
}
