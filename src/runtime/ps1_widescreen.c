#include "ps1_widescreen.h"
#include "ps1_draw_distance.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include "ps1_game.h"
#include "ps1_racers.h"

int32_t ps1_wide_margin = 0;
static bool     g_wide_hud = true;
static bool     g_full_height = false;
static uint64_t g_last_scene = 0;               /* guest time of the last 3D scene */
static uint64_t g_last_book = 0;                /* and of the last picture of the book of the story */

void ps1_widescreen_format(ps1_format_t format) {
    ps1_wide_margin = format == PS1_FORMAT_16_9 ? PS1_WIDE_MARGIN : format == PS1_FORMAT_16_10 ? PS1_WIDE_MARGIN_16_10 : 0;
}
double ps1_widescreen_aspect(void) {
    return ps1_wide_margin == PS1_WIDE_MARGIN ? 16.0 / 9.0 : ps1_wide_margin ? 16.0 / 10.0 : 4.0 / 3.0;
}
void ps1_widescreen_wide_hud(bool on) { g_wide_hud = on; }
void ps1_widescreen_full_height(bool on) { g_full_height = on; }

bool ps1_widescreen_story(void) {
    const uint32_t state = ps1_game_state();
    return state == GAME_STATE_STORY || state == GAME_STATE_STORY_END;
}

/* A 3D scene sets up its clip window every frame; a few VBlanks without one mean
 * that something else is on screen. */
static bool scene_on_screen(void) { return g_last_scene && ps1_hw_now() - g_last_scene < PS1_CPU_HZ / 10u; }

bool ps1_widescreen_to_bottom(void) {
    return ps1_wide_margin ? ps1_widescreen_view() == PS1_VIEW_SCENE : g_full_height && scene_on_screen();
}

ps1_view_t ps1_widescreen_view(void) {
    if (!ps1_wide_margin) return PS1_VIEW_PLAIN;
    if (scene_on_screen()) return PS1_VIEW_SCENE;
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
    if (!ps1_wide_margin && !g_full_height) return;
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
       HUD_ONE_PLAYER = 0x80097E1C, HUD_TWO_PLAYERS = 0x80097E98,
       HUD_GROUPS = 0x8008CE40,                 /* first widget of each group, one after the other */
       GROUP_MAP = 0, GROUP_ORDER = 5, GROUP_POSITION = 6, GROUP_ORDER_MARK = 7,        /* the last three are empty in Time Attack */
       HUD_EDGE = 5,                            /* from the edges of the wide picture. The game leaves, for old televisions: */
       HUD_TOP = 16, HUD_LEFT = 16, HUD_RIGHT = 308, HUD_BOTTOM = 216,
       ORDER_OFF_CENTER = 3,
       MAP_X = 248, MAP_W = 64, MAP_H = 80, MAP_PAGE = 320,
       MIRROR = 0x8007AFA0 };                   /* 2: the course and its map are turned round */
static bool g_hud_on = false;                   /* the array holds the HUD */
static bool g_hud_single = false;               /* for one player */

void ps1_widescreen_layout(uint32_t widgets, uint32_t layout) {
    if (widgets == ps1_mem_read32(NULL, HUD_WIDGETS)) {
        g_hud_single = layout == HUD_ONE_PLAYER;
        g_hud_on = g_hud_single || layout == HUD_TWO_PLAYERS;
    }
}

bool ps1_widescreen_hud_is_wide(void) { return ps1_wide_margin && g_wide_hud; }

static bool in_wide_hud(uint32_t widget) {
    return ps1_widescreen_hud_is_wide() && g_hud_on &&
           widget - ps1_mem_read32(NULL, HUD_WIDGETS) < (HUD_COUNT + ps1_racers_more(PS1_RACER_WIDGETS)) * WIDGET_SIZE;
}
static bool in_group(uint32_t widget, uint32_t group) {
    return g_hud_single && widget >= ps1_mem_read32(NULL, HUD_GROUPS + group * 4u) && widget < ps1_mem_read32(NULL, HUD_GROUPS + (group + 1u) * 4u);
}

/* Where the drawing of the course ends: each has its own, in a texture of 4 bits per pixel. */
static int32_t map_right(void) {
    const uint16_t *vram = ps1_gpu_vram();
    const bool mirror = ps1_mem_read8(NULL, MIRROR) & 2u;
    for (int32_t end = MAP_W; end > 0; end--) {
        const int32_t u = mirror ? MAP_W - end : end - 1;
        for (int32_t v = 0; v < MAP_H; v++)
            if (vram[v * 1024 + MAP_PAGE + u / 4] >> u % 4 * 4 & 15) return MAP_X + end;
    }
    return MAP_X + MAP_W;
}

/* Left: position, gauge, item. Right: times, laps, speed, map. Order of the racers with
 * the mark of the player: at the centre of the room between gauge and times. The rest stays
 * where it is: marks of two players, lap times. For one player everything also goes closer
 * to the edges. */
int32_t ps1_widescreen_widget_x(uint32_t widget) {
    if (!in_wide_hud(widget)) return 0;
    if (in_group(widget, GROUP_ORDER) || in_group(widget, GROUP_ORDER_MARK)) return -ORDER_OFF_CENTER * 256;
    if (in_group(widget, GROUP_MAP)) return (ps1_wide_margin + 320 - HUD_EDGE - map_right()) * 256;
    const int32_t x = (int32_t)ps1_mem_read32(NULL, widget + WIDGET_X) >> 8;
    const int32_t left = g_hud_single ? HUD_LEFT - HUD_EDGE : 0, right = g_hud_single ? 320 - HUD_EDGE - HUD_RIGHT : 0;
    return (x < 80 ? -ps1_wide_margin - left : x >= 232 ? ps1_wide_margin + right : 0) * 256;
}

int32_t ps1_widescreen_widget_y(uint32_t widget) {
    if (!in_wide_hud(widget) || !g_hud_single || in_group(widget, GROUP_MAP)) return 0;
    if (in_group(widget, GROUP_POSITION)) return (240 - HUD_EDGE - HUD_BOTTOM) * 256;
    return ps1_widescreen_widget_x(widget) ? -(HUD_TOP - HUD_EDGE) * 256 : 0;          /* the lap times stay */
}
