/* The last screen of a Grand Prix with ten racers: the podium stays that of the game, the
 * table over it has ten rows instead of six. */
#include "ps1_graphics_menu.h"
#include "ps1_hw.h"
#include "ps1_racers.h"
#include "ps1_runtime.h"
#include <stdio.h>
#include <string.h>

enum {
    FN_SCREEN       = 0x8009E820,               /* this screen, called at every step (M_CHEDIT.BIN) */
    FN_BEFORE       = 0x8009F380, FN_AFTER = 0x8009EA88,        /* what it does at the start and at the end */
    FN_STANDINGS    = 0x800271E0,               /* (table) */
    FN_READ_PADS    = 0x8003B2A8,
    FN_GO_TO        = 0x8003C124,               /* (step) */
    FN_TEXT         = 0x8003CC20,               /* (x, y, text, colour, centered, 0) */
    FN_WINDOW       = 0x8003B6D8,               /* (depth, 2, 0, x1, y1, x2, y2) */
    FN_WIDGET       = 0x80028C20,               /* (widget) */
    FN_SOUND        = 0x80059D44, SOUND_CHOOSE = 2,

    SCREEN = 0x8008D761, SCREEN_RESULTS = 44, SCREEN_STEP = 0x8008D764,
    STEP_ROWS = 2, STEP_WAIT = 3, STEP_SAVE = 4, STEP_LEAVE = 8,
    PADS = 0x8008D410, PAD_SIZE = 0x188, ANY_BUTTON = 0x9FF,
    GAME_DATA = 0x8008D76C, PLAYER_DATA = 0x8008D768,           /* pointers: is there anything to save? */
    WIDGETS_PTR = 0x8007B088, WIDGET_TITLE = 17, TITLE_X = 74, TITLE_Y = 13,
    ICONS_PTR = 0x8007B090,                     /* more widgets of the screen: ours is a copy of the first */
    WIDGET_SIZE = 0x54, WIDGET_X = 0x1C, WIDGET_Y = 0x20, WIDGET_PALETTE = 0x2E, WIDGET_DEPTH = 0x34, WIDGET_PAGE = 0x39,
    WIDGET_FRAME = 0x3C, WIDGET_W = 0x4C, WIDGET_H = 0x4E,

    STANDINGS_ROWS = 4, ROW_SIZE = 20,          /* the table: points, -, -, -, character, -, -, -, rank; text; flag */
    ROW_CHARACTER = 4, ROW_RANK = 8, ROW_NAME = 12, ROW_PLAYER = 16,
    RACERS = 10, TOP = 53, PITCH = 15, WIDGET = 0x8000CF80      /* kernel RAM, after that of ps1_racers.c */
};

static uint32_t rd32(uint32_t a) { return ps1_mem_read32(NULL, a); }
static uint32_t rd8(uint32_t a) { return ps1_mem_read8(NULL, a); }
static void     wr32(uint32_t a, uint32_t v) { ps1_mem_write32(NULL, a, v); }

#define CALL(fn, ...) ps1_menu_call(fn, (int)(sizeof((uint32_t[]){ __VA_ARGS__ }) / 4u), (const uint32_t[]){ __VA_ARGS__ })

static void move_widget(uint32_t widget, int x, int y) {
    wr32(widget + WIDGET_X, (uint32_t)(x * 256));
    wr32(widget + WIDGET_Y, (uint32_t)(y * 256));
}

static void draw_image(uint32_t frame, int x, int y) {
    const uint32_t image = ps1_racers_kept(frame);
    for (uint32_t i = 0; i < WIDGET_SIZE; i += 4u) wr32(WIDGET + i, rd32(rd32(ICONS_PTR) + i));
    for (uint32_t i = 0; i < 12u; i += 4u) wr32(WIDGET + WIDGET_FRAME + i, rd32(image + i));
    move_widget(WIDGET, x, y);
    ps1_mem_write16(NULL, WIDGET + WIDGET_PALETTE, 0x7E00);
    ps1_mem_write16(NULL, WIDGET + WIDGET_DEPTH, 0x7580);       /* in front of the windows */
    ps1_mem_write8(NULL, WIDGET + WIDGET_PAGE, 5);
    ps1_mem_write16(NULL, WIDGET + WIDGET_W, (uint16_t)rd8(image + 10u));
    ps1_mem_write16(NULL, WIDGET + WIDGET_H, (uint16_t)rd8(image + 11u));
    CALL(FN_WIDGET, WIDGET);
}

static void draw_number(uint32_t n, int right, int y, uint32_t shade) {
    char digits[8];
    snprintf(digits, sizeof(digits), "%u", n);
    for (int i = (int)strlen(digits) - 1; i >= 0; i--) {
        const char one[2] = { digits[i], 0 };
        right -= 8;
        CALL(FN_TEXT, (uint32_t)right, (uint32_t)y, ps1_menu_text(one), shade, 0, 0);
    }
}

static int slide(int time) { return time < 12 ? (time - 12) * 25 : 0; }

/* The title and the rows come from the left, one after the other. Returns true when the
 * last is there. */
static bool draw_rows(uint32_t standings, int time) {
    const uint32_t shade = ps1_menu_color("888");
    move_widget(rd32(WIDGETS_PTR) + WIDGET_TITLE * WIDGET_SIZE, slide(time) + TITLE_X, TITLE_Y);
    for (int i = 0; i < RACERS; i++) {
        const uint32_t row = standings + STANDINGS_ROWS + (uint32_t)i * ROW_SIZE;
        const uint32_t character = rd8(row + ROW_CHARACTER), rank = rd8(row + ROW_RANK), player = rd8(row + ROW_PLAYER);
        const int x = slide(time - 2 * i), y = TOP + i * PITCH;
        if (player < 2u) draw_image(15u + player, x + 12, y + 2);
        draw_image(ps1_racers_position_small(rank, 142u + rank), x + 36, y);
        draw_image(ps1_racers_icon(character, 30u + (character < 10u ? character : 10u)), x + 79, y);
        CALL(FN_TEXT, (uint32_t)(x + 160), (uint32_t)(y + 2), rd32(row + ROW_NAME), shade, 1, 0);
        draw_number(rd8(row), x + 240, y + 2, shade);
        draw_image(148u, x + 250, y);
        CALL(FN_WINDOW, 0x7600, 2, 0, (uint32_t)(x + 34), (uint32_t)y, (uint32_t)(x + 289), (uint32_t)(y + PITCH - 1));
    }
    return time >= 12 + 2 * RACERS;
}

bool ps1_racers_results(uint8_t *rdram, void *context, uint32_t screen) {
    static int time = 0;
    const uint32_t step = rd8(SCREEN_STEP);
    const bool ours = screen == FN_SCREEN && rd8(SCREEN) == SCREEN_RESULTS && ps1_racers_more(1);
    ps1_gpu_second_bank(ours);                          /* the images of ps1_racers_kept() */
    if (!ours || (step != STEP_ROWS && step != STEP_WAIT)) {
        time = 0;
        return false;
    }
    const recomp_context_t saved = *(recomp_context_t *)context;
    const uint32_t standings = 0x8008D2A8u + ps1_racers_shift(RACERS_RESULTS);
    ps1_menu_begin(rdram, context);
    ps1_menu_call(FN_READ_PADS, 0, NULL);
    ps1_menu_call(FN_BEFORE, 0, NULL);
    CALL(FN_STANDINGS, standings);

    const uint32_t pressed = ((uint32_t)ps1_mem_read16(NULL, PADS) | ps1_mem_read16(NULL, PADS + PAD_SIZE)) & ANY_BUTTON;
    if (!draw_rows(standings, time++)) {
        if (pressed) time = 1000;
    } else if (step == STEP_ROWS) {
        CALL(FN_GO_TO, STEP_WAIT);
    } else {
        if (time / 15 % 3) CALL(FN_TEXT, 160, 209, ps1_menu_text("PRESS ANY BUTTON"), ps1_menu_color("888"), 1, 0);
        if (pressed) {
            CALL(FN_SOUND, SOUND_CHOOSE);
            CALL(FN_GO_TO, rd32(PLAYER_DATA) != rd32(rd32(GAME_DATA) + 0x10u) ? STEP_SAVE : STEP_LEAVE);
        }
    }
    ps1_menu_call(FN_AFTER, 0, NULL);
    *(recomp_context_t *)context = saved;
    return true;
}
