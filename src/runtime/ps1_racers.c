#include "ps1_racers.h"
#include "ps1_game.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include "ps1_unlock.h"
#include "ps1_widescreen.h"

/* Icons of the eight characters that the HUD of the game shows as "?", and the positions
 * after the sixth. They come from the graphics of the game: the port also builds without
 * that file, and shows "?" in their place. */
#if __has_include("ps1_racers_art.h")
#include "ps1_racers_art.h"
#define HAVE_ART 1
#else
#define HAVE_ART 0
#endif

extern void recomp_dispatch_c(uint8_t *rdram, recomp_context_t *ctx, uint32_t addr);

bool ps1_racers_on = false;

static uint32_t rd32(uint32_t a) { return ps1_mem_read32(NULL, a); }
static uint32_t rd16(uint32_t a) { return ps1_mem_read16(NULL, a); }
static uint32_t rd8(uint32_t a) { return ps1_mem_read8(NULL, a); }
static void     wr32(uint32_t a, uint32_t v) { ps1_mem_write32(NULL, a, v); }
static void     wr16(uint32_t a, uint32_t v) { ps1_mem_write16(NULL, a, (uint16_t)v); }

/* ------------------------------------------------------------------ memory -- */

enum { ORIGINAL = 6, MOST = 10, CHARACTERS = 18, LOADED_CODE = 0x80097A68 };

/* Kernel RAM, after the pages of the pause menu (ps1_graphics_menu.c). */
enum {
    ENTRANTS = 0x80009400, BY_RANK = ENTRANTS + MOST * 48, BY_RANK_SHOWN = BY_RANK + MOST * 4,
    RECORDS = BY_RANK_SHOWN + MOST * 4, TEXTURES = RECORDS + MOST * 28, RESULTS = TEXTURES + MOST * 8,
    BONUS = RESULTS + 4 + MOST * 20, PALETTES = BONUS + MOST * 4, PALETTES_HEADER = 20,
    SOUNDS = PALETTES + 24 + MOST * 512,
    RIVALS = SOUNDS + MOST * 48,                                /* one byte per character */
    LIST = RIVALS + 20,
    GRID = LIST + MOST * 4, GRID_ENTRY = 16,
    ROWS = GRID + MOST * GRID_ENTRY,                            /* layout of the results */
    FRAMES = ROWS + 4 * (1 + MOST * 8 + 2)
};

static const struct { uint32_t from, size, to; } k_moved[] = {
    [RACERS_ENTRANTS]      = { 0x8008C008, ORIGINAL * 48, ENTRANTS },
    [RACERS_BY_RANK]       = { 0x8008CED8, ORIGINAL * 4, BY_RANK },
    [RACERS_BY_RANK_SHOWN] = { 0x8008CEF0, ORIGINAL * 4, BY_RANK_SHOWN },
    [RACERS_RECORDS]       = { 0x8008BDE8, ORIGINAL * 28, RECORDS },
    [RACERS_TEXTURES]      = { 0x8009804C, ORIGINAL * 8, TEXTURES },
    [RACERS_RESULTS]       = { 0x8008D2A8, 4 + ORIGINAL * 20, RESULTS },
    [RACERS_BONUS]         = { 0x8006F774, ORIGINAL * 4, BONUS },
    [RACERS_SOUNDS]        = { 0x800B20A8, ORIGINAL * 48, SOUNDS },
    [RACERS_PALETTES]      = { 0x800B2224, 4, PALETTES },       /* another variable is in the rest of the header */
    [RACERS_TABLES]        = { 0x800B2224 + PALETTES_HEADER, ORIGINAL * 512, PALETTES + PALETTES_HEADER }
};

uint32_t ps1_racers_shift(racers_table_t table) { return ps1_racers_on ? k_moved[table].to - k_moved[table].from : 0u; }

/* The menus and the story have code and data of their own where a race has those tables. */
uint32_t ps1_racers_moved(uint32_t address) {
    for (uint32_t i = 0; i <= RACERS_TABLES; i++)
        if (address - k_moved[i].from < k_moved[i].size)
            return address >= LOADED_CODE && ps1_game_state() != GAME_STATE_RACE ? address : address - k_moved[i].from + k_moved[i].to;
    return address;
}

void ps1_racers_enable(bool on) {
    if (on != ps1_racers_on && ps1_get_global_memory()) {       /* what the menus have already filled in */
        static const racers_table_t KEPT[] = { RACERS_ENTRANTS, RACERS_RECORDS };
        for (int t = 0; t < 2; t++)
            for (uint32_t i = 0; i < k_moved[KEPT[t]].size; i += 4u) {
                const uint32_t old = k_moved[KEPT[t]].from + i, new = k_moved[KEPT[t]].to + i;
                if (on) wr32(new, rd32(old)); else wr32(old, rd32(new));
            }
    }
    ps1_racers_on = on;
}

/* The copies of the files are read and never written: they can stay out of the state that
 * --60fps saves and restores. */
enum { FILES = 0x80000000 + PS1_EXTRA_RAM, COPIES = FILES + 0x100000, COPIES_END = FILES + PS1_EXTRA_RAM_SIZE };
static uint32_t g_next_copy = COPIES;

uint32_t ps1_racers_files(uint32_t address) { return ps1_racers_on ? FILES : address; }

bool ps1_racers_copy(uint32_t size, uint32_t *pointer) {
    size = (size + 7u) & ~7u;
    if (!ps1_racers_on || g_next_copy + size > COPIES_END) return false;
    *pointer = g_next_copy;
    g_next_copy += size;
    return true;
}

bool ps1_racers_owns(uint32_t pointer) { return pointer >= COPIES && pointer < COPIES_END; }

/* ----------------------------------------------------------------- numbers -- */

enum { RACER_COUNT = 0x8007AE34, DEMO = 0x8007AFAB, CHOSEN = 0x8007AE42 };

uint32_t ps1_racers_in_grand_prix(void) { return ps1_racers_on && !rd8(DEMO) ? MOST : ORIGINAL; }
uint32_t ps1_racers_max(void) { return ps1_racers_on ? MOST : ORIGINAL; }

static uint32_t after_sixth(void) {
    const uint32_t count = ps1_racers_on ? rd16(RACER_COUNT) : 0u;
    return count > ORIGINAL ? count - ORIGINAL : 0u;
}
uint32_t ps1_racers_more(uint32_t each) { return each * after_sixth(); }

/* Six racers come from lists of eight characters at most: ten need more. They are the ten of
 * the start, and with Unlock All the hidden ones too, except three that are only for the
 * players: SS Invincible has twice the speed of the others, Cactuar and Jack half of it.
 * The screens that ask who plays say so for the first six only: the others are never players. */
void ps1_racers_rivals(uint32_t *count, uint32_t *list) {
    enum { PLAYER = 0x28, VIEW = 0x2E, COMPUTER = 2, NONE = 0xFF, AT_START = 10, CACTUAR = 13, SS_INVINCIBLE = 16, JACK = 17 };
    if (!after_sixth()) return;
    for (uint32_t i = ORIGINAL; i < MOST; i++) {
        ps1_mem_write8(NULL, ENTRANTS + i * 48u + PLAYER, COMPUTER);
        ps1_mem_write8(NULL, ENTRANTS + i * 48u + VIEW, NONE);
    }
    const uint32_t characters = ps1_unlock_enabled() ? CHARACTERS : AT_START;
    uint32_t rivals = 0;
    for (uint32_t i = 0; i < characters; i++)
        if (i != CACTUAR && i != SS_INVINCIBLE && i != JACK) ps1_mem_write8(NULL, RIVALS + rivals++, (uint8_t)i);
    *count = rivals;
    *list = RIVALS;
}

/* Spectator Mode: six at most are chosen in the menu, or drawn there. The function that
 * draws the rivals leaves out who is already in and goes on from the seventh. */
void ps1_racers_spectator(uint8_t *rdram, void *context, uint32_t fn) {
    recomp_context_t *ctx = context;
    uint32_t count = 0, list = 0;
    ps1_racers_rivals(&count, &list);
    if (!count) return;
    const uint32_t chosen = rd8(CHOSEN);
    ps1_mem_write8(NULL, CHOSEN, ORIGINAL);
    ctx->r4 = count;
    ctx->r5 = list;
    recomp_dispatch_c(rdram, ctx, fn);
    ps1_mem_write8(NULL, CHOSEN, (uint8_t)chosen);
}

uint32_t ps1_racers_list(uint32_t stack) { return after_sixth() ? (uint32_t)LIST : stack; }

/* 9, 6, 3, 1, 0, 0: the table ends there, and nobody after the sixth can get more. */
uint32_t ps1_racers_points(uint32_t rank, uint32_t points) { return rank < ORIGINAL ? points : 0u; }

/* The game gives the same place to who has the same points. Without any they would be up to
 * ten: these keep the order of the table. */
uint32_t ps1_racers_standing(uint32_t row, uint32_t rank, uint32_t points) { return after_sixth() && !points ? row : rank; }

/* Two files, half a row apart, that go on behind the sixth. */
uint32_t ps1_racers_start(uint32_t positions) {
    if (!after_sixth()) return positions;
    for (uint32_t i = 0; i < ORIGINAL * GRID_ENTRY; i += 4u) wr32(GRID + i, rd32(positions + i));
    for (uint32_t i = ORIGINAL; i < MOST; i++)
        for (uint32_t k = 0; k < GRID_ENTRY; k += 4u) {
            const uint32_t at = GRID + i * GRID_ENTRY + k, ahead = rd32(at - 2u * GRID_ENTRY);
            wr32(at, k == 0 || k == 8u ? 2u * ahead - rd32(at - 4u * GRID_ENTRY) : ahead);     /* x and z; height and direction */
        }
    return GRID;
}

/* ---------------------------------------------------------- textures, HUD -- */

/* The first bank of VRAM has room for six characters, and for only two of the largest,
 * 192 halfwords wide. Four more places of that size are in the second. */
enum { BANK = 512, WIDE_PLACES = 6 };
static const uint16_t k_textures[MOST][4] = {
    { 0x340, 0, 0, 480 }, { 0x240, 256, 0, 481 },
    { 0, BANK, 0, BANK + 256 }, { 192, BANK, 0, BANK + 257 }, { 384, BANK, 0, BANK + 258 }, { 576, BANK, 0, BANK + 259 },
    { 0x2C0, 0, 0, 482 }, { 0x240, 0, 0, 483 }, { 0x1C0, 0, 0, 484 }, { 0x1C0, 256, 0, 485 }
};
uint32_t ps1_racers_wide_textures(void) { return ps1_racers_on ? WIDE_PLACES : 2u; }

/* A sprite has the page of its textures in a byte: x / 64 | y / 256 << 4. In the second bank
 * that reaches a bit that in a primitive is not part of the page. */
uint32_t ps1_racers_page(uint32_t page, uint32_t base) {
    return ps1_racers_on && (base & 0xE0u) == 0x20u ? (page + (base & 0x1Fu)) | PS1_SECOND_BANK_MODE : page + base;
}
uint32_t ps1_racers_polygon_page(uint32_t page, uint32_t base) {
    return ps1_racers_on && (base & 0xE0u) == 0x20u ? (page + (base & 0x1Fu)) | PS1_SECOND_BANK_POLYGON : page + base;
}
uint32_t ps1_racers_image_page(uint32_t page, uint32_t base, uint32_t image) {
    const uint32_t sum = ps1_racers_polygon_page(page, base);
    return ps1_racers_on && (image & PS1_SECOND_BANK_MODE) ? sum | PS1_SECOND_BANK_POLYGON : sum;
}

/* Images of the HUD: a word with their number, then 12 bytes each: -, page, palette, u, v,
 * w, h; page and palette are added to those of the widget. Ours follow them, in the last
 * page of the second bank. */
enum {
    FRAME_COUNT = 149, FRAME_SIZE = 12, FRAME_PLAYER = 15, FRAME_ICON = 30, FRAME_POSITION_SMALL = 142, FRAME_UNKNOWN = 40, FRAME_NAME = 135,
    ICONS = FRAME_COUNT, ICON_COUNT = CHARACTERS - 10,
    POSITIONS = ICONS + ICON_COUNT, POSITIONS_SMALL = POSITIONS + MOST - ORIGINAL,
    NAMES = POSITIONS_SMALL + MOST - ORIGINAL, KEPT = NAMES + MOST - ORIGINAL,
    WIDGET_PAGE = 5, WIDGET_PALETTE = 0x7E00, NAME_PALETTE = 0x90,
    ART_X = 768, ART_Y = BANK, ART_PALETTES_Y = BANK + 288, NAMES_V = 48, NAME_W = 100, NAME_H = 12
};

/* What the last screen of a Grand Prix needs of the HUD, whose textures are gone by then:
 * a copy of these, in the page before the last. */
static const struct { uint8_t first, count; } k_kept[] = {
    { FRAME_ICON, 10 }, { FRAME_POSITION_SMALL, ORIGINAL + 1 }, { FRAME_PLAYER, 2 }, { FRAME_UNKNOWN, 1 }
};
enum { KEPT_COUNT = 10 + ORIGINAL + 1 + 2 + 1, KEPT_X = ART_X + 64, KEPT_W = 32, KEPT_H = 16 };

static void send(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *pixels) {     /* w in halfwords, even */
    ps1_gpu_gp0_write(0xA0000000u);
    ps1_gpu_gp0_write(y << 16 | x);
    ps1_gpu_gp0_write(h << 16 | w);
    for (uint32_t i = 0; i < w * h; i += 2u) ps1_gpu_gp0_write((uint32_t)pixels[i + 1u] << 16 | pixels[i]);
}

static void add_frame(uint32_t frame, uint32_t x_page, uint32_t u, uint32_t v, uint32_t w, uint32_t h, uint32_t palette) {
    const uint32_t at = FRAMES + 4u + frame * FRAME_SIZE;
    wr32(at, 0);
    wr16(at + 4u, (PS1_SECOND_BANK_MODE | x_page / 64u) - WIDGET_PAGE);
    wr16(at + 6u, palette);
    wr32(at + 8u, u | v << 8 | w << 16 | h << 24);
}

static void add_art(void) {
#if HAVE_ART
    static const struct { const racers_art_t *art; uint32_t first, count, u, v, w, h; } SETS[] = {
        { k_art_icons, ICONS, ICON_COUNT, 0, 0, 16, 16 },
        { k_art_positions_small, POSITIONS_SMALL, MOST - ORIGINAL, 128, 0, 32, 16 },
        { k_art_positions, POSITIONS, MOST - ORIGINAL, 0, 16, 32, 32 }
    };
    uint32_t palette = 0;
    for (int s = 0; s < 3; s++)
        for (uint32_t i = 0; i < SETS[s].count; i++, palette++) {
            const uint32_t u = SETS[s].u + i * SETS[s].w, x = ART_X + palette * 16u;
            send(ART_X + u / 4u, ART_Y + SETS[s].v, SETS[s].w / 4u, SETS[s].h, SETS[s].art[i].pixels);
            send(x, ART_PALETTES_Y, 16, 1, SETS[s].art[i].palette);
            add_frame(SETS[s].first + i, ART_X, u, SETS[s].v, SETS[s].w, SETS[s].h, (ART_PALETTES_Y * 64u + x / 16u) - WIDGET_PALETTE);
        }
#endif
}

uint32_t ps1_racers_frames(uint32_t table) {
    if (!ps1_racers_on) return table;
    for (uint32_t i = 0; i < 4u + FRAME_COUNT * FRAME_SIZE; i += 4u) wr32(FRAMES + i, rd32(table + i));
    for (uint32_t i = 0; i < MOST - ORIGINAL; i++)
        add_frame(NAMES + i, ART_X, i % 2u * NAME_W, NAMES_V + i / 2u * 16u, NAME_W, NAME_H, NAME_PALETTE);
    wr32(FRAMES, KEPT + KEPT_COUNT);
    add_art();
    return FRAMES;
}

/* The next courses of a Grand Prix use the textures that the first has loaded. */
void ps1_racers_begin(void) { ps1_gpu_second_bank(ps1_racers_on); }
void ps1_racers_finish(void) { ps1_gpu_second_bank(false); }

void ps1_racers_prepare(void) {
    if (!ps1_racers_on) return;
    ps1_gpu_second_bank(true);
    g_next_copy = COPIES;
    for (uint32_t i = 0; i < MOST; i++) {
        for (uint32_t k = 0; k < 4u; k++) wr16(TEXTURES + i * 8u + k * 2u, k_textures[i][k]);
        wr32(BONUS + i * 4u, rd32(k_moved[RACERS_BONUS].from + (i < ORIGINAL ? i : ORIGINAL - 1u) * 4u));
    }
}

static uint32_t art(uint32_t frame) { return HAVE_ART ? frame : (uint32_t)FRAME_UNKNOWN; }

uint32_t ps1_racers_icon(uint32_t character, uint32_t frame) {
    return ps1_racers_on && character >= 10u && character < CHARACTERS ? art(ICONS + character - 10u) : frame;
}
uint32_t ps1_racers_position(uint32_t rank, uint32_t frame) { return ps1_racers_on && rank >= ORIGINAL ? art(POSITIONS + rank - ORIGINAL) : frame; }
uint32_t ps1_racers_position_small(uint32_t rank, uint32_t frame) { return ps1_racers_on && rank >= ORIGINAL ? art(POSITIONS_SMALL + rank - ORIGINAL) : frame; }
uint32_t ps1_racers_name(uint32_t racer, uint32_t frame) { return ps1_racers_on && racer >= ORIGINAL ? NAMES + racer - ORIGINAL : frame; }

/* The function that writes the names in VRAM has arrays for six: the others follow with a
 * second call, which counts from the seventh. */
static uint32_t g_first_name = 0;
uint32_t ps1_racers_name_first(void) { return g_first_name; }
uint32_t ps1_racers_name_y(uint32_t y) { return ps1_racers_on && (y & 0x8000u) ? BANK + (y & 0xFFu) : y; }

void ps1_racers_names(uint8_t *rdram, void *context, uint32_t fn) {
    recomp_context_t *ctx = context;
    const uint32_t more = after_sixth(), count = rd16(RACER_COUNT);
    if (more) wr16(RACER_COUNT, ORIGINAL);
    recomp_dispatch_c(rdram, ctx, fn);
    if (!more) return;
    g_first_name = ORIGINAL;
    wr16(RACER_COUNT, more);
    recomp_dispatch_c(rdram, ctx, fn);
    g_first_name = 0;
    wr16(RACER_COUNT, count);
}

/* Order of the racers. Ten icons are as wide as half of the 4:3 picture, where the gauge and
 * the times leave less than that: there they make two rows of five, and the second goes
 * down when the mark of the player needs the room between them. */
enum { WIDGET_X = 0x1C, WIDGET_Y = 0x20, ICON = 16, ORDER_Y = 16,
       ORDER_X = 96, COLUMNS = 5, COLUMNS_X = 134, COLUMNS_Y = 10,
       RACERS_PTR = 0x8007B040, RACER_SIZE = 0x2C4, RACER_RANK = 0x27A, VIEW_RACER = 0x800B21FC };

static void icon_at(uint32_t rank, int32_t *x, int32_t *y) {
    if (ps1_widescreen_hud_is_wide()) {
        *x = ORDER_X + (int32_t)rank * ICON;
        *y = ORDER_Y;
        return;
    }
    const uint32_t player = rd8(rd32(RACERS_PTR) + rd8(VIEW_RACER) * RACER_SIZE + RACER_RANK);
    *x = COLUMNS_X + (int32_t)(rank % COLUMNS) * ICON;
    *y = COLUMNS_Y + (rank < COLUMNS ? 0 : player < COLUMNS ? 2 * ICON : ICON);
}

void ps1_racers_place_icon(uint32_t widget, uint32_t rank) {
    if (!after_sixth()) return;
    int32_t x, y;
    icon_at(rank, &x, &y);
    wr32(widget + WIDGET_X, (uint32_t)(x * 256));
    wr32(widget + WIDGET_Y, rd32(widget + WIDGET_Y) + (uint32_t)((y - ORDER_Y) * 256));        /* it jumps when the racer is hit */
}

void ps1_racers_place_mark(uint32_t widget, uint32_t rank) {
    if (!after_sixth()) return;
    int32_t x, y;
    icon_at(rank, &x, &y);
    wr32(widget + WIDGET_X, (uint32_t)(x * 256));
    wr32(widget + WIDGET_Y, (uint32_t)((y + ICON) * 256));
}

static void keep_frames(void) {
    const uint16_t *vram = ps1_gpu_vram();
    for (uint32_t k = 0, slot = 0; k < sizeof(k_kept) / sizeof(k_kept[0]); k++)
        for (uint32_t i = 0; i < k_kept[k].count; i++, slot++) {
            const uint32_t at = FRAMES + 4u + (k_kept[k].first + i) * FRAME_SIZE;
            const uint32_t page = rd16(at + 4u) + WIDGET_PAGE, colors = (rd16(at + 6u) + WIDGET_PALETTE) & 0xFFFFu;
            const uint32_t u = rd8(at + 8u), v = rd8(at + 9u), w = rd8(at + 10u), h = rd8(at + 11u);
            const uint32_t x = KEPT_X * 4u + slot % 8u * KEPT_W, y = ART_Y + slot / 8u * KEPT_H;
            uint16_t pixels[KEPT_W / 4 * KEPT_H] = { 0 };
            for (uint32_t t = 0; t < h && t < KEPT_H; t++)
                for (uint32_t s = 0; s < w && s < KEPT_W; s++) {
                    const uint32_t from = (page & 15u) * 256u + u + s, row = (page >> 4 & 1u) * 256u + v + t;
                    pixels[t * KEPT_W / 4 + s / 4u] |= (uint16_t)((vram[row * 1024u + from / 4u] >> from % 4u * 4u & 15u) << s % 4u * 4u);
                }
            const uint32_t palette_x = ART_X + slot % 16u * 16u, palette_y = ART_PALETTES_Y + 1u + slot / 16u;
            send(x / 4u, y, KEPT_W / 4, KEPT_H, pixels);
            send(palette_x, palette_y, 16, 1, &vram[(colors >> 6) * 1024u + (colors & 63u) * 16u]);
            add_frame(KEPT + slot, KEPT_X, x % 256u, y % 256u, w, h, palette_y * 64u + palette_x / 16u - WIDGET_PALETTE);
        }
}

uint32_t ps1_racers_kept(uint32_t frame) {
    for (uint32_t k = 0, slot = 0; k < sizeof(k_kept) / sizeof(k_kept[0]); slot += k_kept[k++].count)
        if (frame - k_kept[k].first < k_kept[k].count) frame = KEPT + slot + frame - k_kept[k].first;
    return FRAMES + 4u + frame * FRAME_SIZE;
}

/* Results. The layout of the game: a title, six rows of eight pieces 25 lines apart, a text
 * and the end; four bytes each: x and flags, y, kind. Ours has the rows closer. */
enum { RESULT_PIECES = 8, RESULT_ROW_Y = 45, RESULT_TITLE_Y = 13, RESULT_FIRST_Y = 32, RESULT_STEP = 16, RESULT_HEIGHT = 15 };

uint32_t ps1_racers_result_rows(uint32_t layout) {
    if (!after_sixth()) return layout;
    keep_frames();
    const uint32_t row = layout + 4u, end = row + ORIGINAL * RESULT_PIECES * 4u;
    uint32_t to = ROWS;
    wr32(to, (rd32(layout) & 0xFF00FFFFu) | RESULT_TITLE_Y << 16);
    to += 4u;
    for (uint32_t i = 0; i < MOST; i++)
        for (uint32_t k = 0; k < RESULT_PIECES; k++, to += 4u) {
            const uint32_t piece = rd32(row + k * 4u), down = (piece >> 16 & 0xFFu) - RESULT_ROW_Y;
            wr32(to, (piece & 0xFF00FFFFu) | (RESULT_FIRST_Y + i * RESULT_STEP + (down ? down - 1u : 0u)) << 16);
        }
    wr32(to, rd32(end));
    wr32(to + 4u, rd32(end + 4u));
    return ROWS;
}

uint32_t ps1_racers_result_height(uint32_t height) { return after_sixth() ? (uint32_t)RESULT_HEIGHT : height; }
