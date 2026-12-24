#include "ps1_graphics_menu.h"
#include "ps1_game.h"
#include "ps1_hw.h"
#include "ps1_racers.h"
#include "ps1_unlock.h"
#include "ps1_runtime.h"
#include "settings.h"
#include <string.h>

extern void recomp_dispatch_c(uint8_t *rdram, recomp_context_t *ctx, uint32_t addr);

/* ---------------------------------------------------- addresses of the game */

enum {
    FN_OPTIONS     = 0x800AA6BC,                /* OPTIONS, called at every step (M_MDSEL.BIN) */
    FN_READ_PADS   = 0x8003B2A8,
    FN_FADE_IN     = 0x8004D34C,                /* (0 or 1) display enabled */
    FN_FADE_OUT    = 0x8003C860,                /* (0x40, steps) */
    FN_IS_FADING   = 0x8003C784,
    FN_NEXT_SCREEN = 0x8003C0E0,                /* (screen) */
    FN_AFTER       = 0x8003C0D4,                /* (screen that follows the end of this one) */
    FN_TEXT        = 0x8003CC20,                /* (x, y, text, colour, centered, 0) */
    FN_TEXT_PLAYER = 0x8003CE4C,                /* (x, y, text, " ", text, colour, centered, 0) */
    FN_QUAD        = 0x8003C9B4,                /* (corners, depth, 2 = semi-transparent, 0) */
    FN_WINDOW      = 0x800114EC,                /* (0, x1, y1, x2, y2, 0) */
    FN_WIDGET      = 0x80028C20,                /* (widget) */
    FN_WIDGET_SHOW = 0x80029FF0,                /* (widget, 0 or 1) */
    FN_SOUND       = 0x80059D44,                /* (1 move, 2 choose, 3 back) */
    FN_SOUND_RESET = 0x8001E768, FN_SOUND_VOLUME = 0x8005A78C,  /* after Mono / Stereo */

    SCREEN_STEP    = 0x8008D764,                /* byte: 0 appearing, 1 working, 2-3 leaving */
    SCREEN_END     = 0x15, SCREEN_MODE = 10, SCREEN_RECORDS = 0x16, SCREEN_CONTROLLER = 0x22,
    SCREEN_SOUND   = 0x25, SCREEN_MOVIE = 0x28,
    PRIMITIVE_PTR  = 0x8007AF94,                /* where the next one for the GPU goes */
    PADS           = 0x8008D410, PAD_SIZE = 0x188,      /* halfword: buttons just pressed */
    WIDGETS_PTR    = 0x8007B088, WIDGET_SIZE = 0x54, WIDGET_X = 0x1C, WIDGET_Y = 0x20,
    WIDGET_ROW     = 2, WIDGET_TITLE = 11, WIDGET_CURSOR = 12,

    SELECTED       = 0x800AF158,                /* bytes: row, movie, MIRROR MODE unlocked */
    MOVIE          = 0x800AF159, MIRROR_UNLOCKED = 0x800AF15A,
    GAME_DATA_PTR  = 0x8008D76C, MOVIES_SEEN = 0x18, SWITCHES = 0x1A,
    ARROW_LEFT_TIME = 0x8008D784, ARROW_RIGHT_TIME = 0x8008D788, ARROW_BLINK = 0x8008D78C,

    STRINGS        = 0x8006C650,                /* pointers */
    STRING_ROWS    = 0x57, STRING_MOVIES = 0x58 + 12, HELP = 0x800990D8,        /* halfwords, two per row */
    BRIGHT         = 0x80099104, DARK = 0x800990FC,     /* colours: "~c888", "~c444" */
    ARROW_LEFT     = 0x8009910C, ARROW_RIGHT = 0x80099110, SPACE = 0x80099114,

    SCRATCH        = 0x80006000                 /* kernel RAM that nobody uses: our strings */
};

enum { PAD_UP = 0x1000, PAD_RIGHT = 0x2000, PAD_DOWN = 0x4000, PAD_LEFT = 0x8000, PAD_CIRCLE = 0x20, PAD_CROSS = 0x40,
       PAD_L1 = 0x04, PAD_R1 = 0x08 };
enum { SOUND_MOVE = 1, SOUND_CHOOSE = 2, SOUND_BACK = 3 };

/* ------------------------------------------------------------- calling it -- */

static uint8_t          *g_ram;
static recomp_context_t *g_cpu;
static uint32_t          g_text;                /* next free byte of SCRATCH */

static uint32_t rd32(uint32_t a) { return ps1_mem_read32(NULL, a); }
static uint32_t rd8(uint32_t a) { return ps1_mem_read8(NULL, a); }

static uint32_t call(uint32_t fn, int n, const uint32_t *a) {
    g_cpu->r29 -= 64;
    for (int i = 4; i < n; i++) ps1_mem_write32(NULL, g_cpu->r29 + (uint32_t)i * 4u, a[i]);
    if (n > 0) g_cpu->r4 = a[0];
    if (n > 1) g_cpu->r5 = a[1];
    if (n > 2) g_cpu->r6 = a[2];
    if (n > 3) g_cpu->r7 = a[3];
    recomp_dispatch_c(g_ram, g_cpu, fn);
    g_cpu->r29 += 64;
    return g_cpu->r2;
}
#define CALL(fn, ...) call(fn, (int)(sizeof((uint32_t[]){ __VA_ARGS__ }) / 4u), (const uint32_t[]){ __VA_ARGS__ })
#define CALL0(fn) call(fn, 0, NULL)

static uint32_t string(uint32_t i) { return rd32(STRINGS + i * 4u); }

/* ASCII to the two-byte characters of the game: row and column of the font. */
static uint32_t encode(const char *s) {
    static const char *const ROWS[5] = {
        " 0123456789!\"\"&'()", "ABCDEFGHIJKLMNOPQRSTU", "VWXYZ+,-./:;<=>?", "abcdefghijklmnopqrstu", "vwxyz"
    };
    const uint32_t start = g_text;
    for (; *s; s++) {
        uint32_t row = 0;
        const char *c = NULL;
        while (row < 5 && !(c = strchr(ROWS[row], *s))) row++;
        if (!c) continue;
        ps1_mem_write8(NULL, g_text++, (uint8_t)(0xA0u + row));
        ps1_mem_write8(NULL, g_text++, (uint8_t)(0xA0 + (c - ROWS[row])));
    }
    ps1_mem_write8(NULL, g_text++, 0);
    return start;
}

enum { SYMBOL_LEFT = 4, SYMBOL_RIGHT = 5 };      /* the last row of the font */
static uint32_t symbol(uint32_t column) {
    const uint32_t start = g_text;
    ps1_mem_write8(NULL, g_text++, 0xA5);
    ps1_mem_write8(NULL, g_text++, (uint8_t)(0xA0u + column));
    ps1_mem_write8(NULL, g_text++, 0);
    return start;
}

static uint32_t color(const char *digits) {     /* red, green, blue: 0-9, 8 is neutral */
    const uint32_t start = g_text;
    ps1_mem_write8(NULL, g_text++, '~');
    ps1_mem_write8(NULL, g_text++, 'c');
    for (int i = 0; i < 4; i++) ps1_mem_write8(NULL, g_text++, (uint8_t)digits[i]);
    return start;
}

/* In a race with rivals their textures cover the font. A copy, taken from a menu, goes where
 * the page of the HUD is always empty; the colours of the font stay in their place. */
enum { FONT_X = 512, FONT_Y = 0, FONT_W = 64, FONT_H = 64, FONT_SUM = 0xB01503E0,       /* halfwords */
       RACE_FONT_X = 384, RACE_FONT_PAGE = 256, RACE_FONT_V = 136, RACE_FONT_TPAGE = 0x16 };
static uint16_t g_font[FONT_H][FONT_W];
static bool     g_have_font = false, g_race_font = false;

static void keep_font(void) {
    if (g_have_font) return;
    uint32_t sum = 0;
    for (int y = 0; y < FONT_H; y++)
        for (int x = 0; x < FONT_W; x++) sum = sum * 31u + (g_font[y][x] = ps1_gpu_vram()[(FONT_Y + y) * 1024 + FONT_X + x]);
    g_have_font = sum == FONT_SUM;              /* otherwise it is not loaded yet */
}

static void send_race_font(void) {
    ps1_gpu_gp0_write(0xA0000000u);
    ps1_gpu_gp0_write((uint32_t)(RACE_FONT_PAGE + RACE_FONT_V) << 16 | RACE_FONT_X);
    ps1_gpu_gp0_write((uint32_t)FONT_H << 16 | FONT_W);
    for (int y = 0; y < FONT_H; y++)
        for (int x = 0; x < FONT_W; x += 2) ps1_gpu_gp0_write((uint32_t)g_font[y][x + 1] << 16 | g_font[y][x]);
}

static void text(int x, int y, uint32_t s, uint32_t shade, bool centered) {
    uint32_t p = rd32(PRIMITIVE_PTR);
    CALL(FN_TEXT, (uint32_t)x, (uint32_t)y, s, shade, centered, 0);
    if (!g_race_font) return;
    for (const uint32_t end = rd32(PRIMITIVE_PTR); p < end; p += 4u + 4u * rd8(p + 3u)) {
        if (rd8(p + 7u) == 0xE1) ps1_mem_write32(NULL, p + 4u, (rd32(p + 4u) & ~0x1Fu) | RACE_FONT_TPAGE);
        else ps1_mem_write8(NULL, p + 13u, (uint8_t)(rd8(p + 13u) + RACE_FONT_V));      /* a letter: v */
    }
}

static void quad(int x1, int y1, int x2, int y2, uint8_t r, uint8_t g, uint8_t b) {
    const uint32_t q = SCRATCH + 0xF00u;
    const int16_t at[8] = { (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y1, (int16_t)x1, (int16_t)y2, (int16_t)x2, (int16_t)y2 };
    ps1_mem_write32(NULL, q + 4u, (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16);
    for (uint32_t i = 0; i < 8; i++) ps1_mem_write16(NULL, q + 8u + i * 2u, (uint16_t)at[i]);
    CALL(FN_QUAD, q, 0x7600, 2, 0);
}

static uint32_t widget(uint32_t i) { return rd32(WIDGETS_PTR) + i * WIDGET_SIZE; }
static void move_widget(uint32_t i, int x, int y) {
    ps1_mem_write32(NULL, widget(i) + WIDGET_X, (uint32_t)(x * 256));
    ps1_mem_write32(NULL, widget(i) + WIDGET_Y, (uint32_t)(y * 256));
}
static void show_widget(uint32_t i, bool on) {
    const uint32_t flags = rd32(widget(i));
    ps1_mem_write32(NULL, widget(i), on ? flags | 2u : flags & ~2u);
}

static void sound(uint32_t s) { CALL(FN_SOUND, s); }
static uint32_t pressed(void) {
    CALL0(FN_READ_PADS);
    return (uint32_t)ps1_mem_read16(NULL, PADS) | ps1_mem_read16(NULL, PADS + PAD_SIZE);
}
static void go_to_step(uint32_t step) { ps1_mem_write8(NULL, SCREEN_STEP, (uint8_t)step); }

void ps1_menu_begin(uint8_t *rdram, void *ctx) {
    g_ram = rdram;
    g_cpu = ctx;
    g_text = SCRATCH;
}
uint32_t ps1_menu_call(uint32_t fn, int count, const uint32_t *arguments) { return call(fn, count, arguments); }
uint32_t ps1_menu_text(const char *ascii) { return encode(ascii); }
uint32_t ps1_menu_color(const char *digits) { return color(digits); }

/* ---------------------------------------------------------------- OPTIONS -- */

/* The rows of the screen. The game numbers them 0-8 and leaves an empty line for
 * number 7, MIRROR MODE, until it is unlocked: ours goes there, or after it. */
enum { ROW_RECORDS, ROW_CONTROLLER, ROW_SOUND_ROOM, ROW_MOVIE, ROW_SOUND, ROW_HANDICAP1, ROW_HANDICAP2,
       ROW_MIRROR, ROW_RETURN, ROW_GRAPHICS };
static const uint8_t ROWS_LOCKED[] = { 0, 1, 2, 3, 4, 5, 6, ROW_GRAPHICS, ROW_RETURN };
static const uint8_t ROWS_ALL[] = { 0, 1, 2, 3, 4, 5, 6, ROW_MIRROR, ROW_GRAPHICS, ROW_RETURN };
static const uint8_t *g_rows;
static int  g_row_count, g_pitch;

static bool g_open = false;                     /* the Graphics Set-up screen */
static int  g_choice = 0;                       /* its setting; after the last, the way back */
static int  g_page = 0;

static void open_graphics(void) {
    g_open = true;
    g_choice = g_page = 0;
}

static int selected_line(void) {
    for (int i = 0; i < g_row_count; i++) if (g_rows[i] == rd8(SELECTED)) return i;
    return 0;
}

static uint32_t switch_bit(uint32_t row) {      /* in the saved data of the game */
    return row == ROW_SOUND ? 1u : row == ROW_HANDICAP1 ? 4u : row == ROW_HANDICAP2 ? 8u : row == ROW_MIRROR ? 2u : 0u;
}

static void change_movie(int step) {
    const uint32_t seen = ps1_mem_read16(NULL, rd32(GAME_DATA_PTR) + MOVIES_SEEN);
    if (seen < 2u) return;
    ps1_mem_write32(NULL, step > 0 ? ARROW_RIGHT_TIME : ARROW_LEFT_TIME, 0);
    ps1_mem_write32(NULL, step > 0 ? ARROW_LEFT_TIME : ARROW_RIGHT_TIME, 0x23);
    ps1_mem_write32(NULL, ARROW_BLINK, 0x23);
    int movie = (int)rd8(MOVIE);
    do movie = (movie + step + 12) % 12; while (!(seen >> movie & 1u));
    ps1_mem_write8(NULL, MOVIE, (uint8_t)movie);
    sound(SOUND_MOVE);
}

static void blink_arrows(void) {
    if (rd8(SELECTED) != ROW_MOVIE) {
        ps1_mem_write32(NULL, ARROW_LEFT_TIME, 0x14);
        ps1_mem_write32(NULL, ARROW_RIGHT_TIME, 0x14);
        ps1_mem_write32(NULL, ARROW_BLINK, 0x14);
        return;
    }
    const uint32_t a = rd32(ARROW_LEFT_TIME) < 0x10u ? ARROW_LEFT_TIME : rd32(ARROW_RIGHT_TIME) < 0x10u ? ARROW_RIGHT_TIME : ARROW_BLINK;
    const uint32_t v = rd32(a) + 1u;
    ps1_mem_write32(NULL, a, a == ARROW_BLINK && v > 0x31u ? 0u : v);
}

static void options_input(void) {
    const uint32_t pad = pressed(), row = rd8(SELECTED), bit = switch_bit(row);
    if (pad & PAD_CROSS) {
        uint32_t next = 0;
        switch (row) {
        case ROW_RECORDS:    next = SCREEN_RECORDS; break;
        case ROW_CONTROLLER: next = SCREEN_CONTROLLER; break;
        case ROW_SOUND_ROOM: next = SCREEN_SOUND; break;
        case ROW_MOVIE:      next = SCREEN_MOVIE; break;
        case ROW_RETURN:     next = SCREEN_MODE; break;
        case ROW_GRAPHICS:   open_graphics(); sound(SOUND_CHOOSE); return;
        default: return;
        }
        CALL(FN_AFTER, next);
        sound(SOUND_CHOOSE);
        go_to_step(2);
        return;
    }
    if (pad & PAD_CIRCLE) {
        sound(SOUND_BACK);
        CALL(FN_AFTER, SCREEN_MODE);
        go_to_step(2);
        return;
    }
    if (pad & (PAD_LEFT | PAD_RIGHT)) {
        if (bit) {
            const uint32_t a = rd32(GAME_DATA_PTR) + SWITCHES;
            ps1_mem_write8(NULL, a, (uint8_t)(rd8(a) ^ bit));
            sound(SOUND_MOVE);
            if (bit == 1u) {
                CALL0(FN_SOUND_RESET);
                CALL(FN_SOUND_VOLUME, 0x7F);
            }
        } else if (row == ROW_MOVIE) {
            change_movie(pad & PAD_LEFT ? -1 : 1);
        }
    } else if (pad & (PAD_UP | PAD_DOWN)) {
        const int line = (selected_line() + (pad & PAD_UP ? g_row_count - 1 : 1)) % g_row_count;
        ps1_mem_write8(NULL, SELECTED, g_rows[line]);
        sound(SOUND_MOVE);
    }
    blink_arrows();
}

static void draw_switch(int x_on, int x_off, int y, uint32_t on, uint32_t off, bool is_on) {
    text(x_on, y, string(on), is_on ? BRIGHT : DARK, false);
    text(x_off, y, string(off), is_on ? DARK : BRIGHT, false);
}

static void draw_options(void) {
    const uint32_t data = rd32(GAME_DATA_PTR), on = rd8(data + SWITCHES), row = rd8(SELECTED);
    const int line = selected_line();
    move_widget(WIDGET_CURSOR, 40, 37 + line * g_pitch);
    show_widget(WIDGET_CURSOR, true);
    show_widget(WIDGET_TITLE, true);

    for (int i = 0; i < g_row_count; i++) {
        const int y = 49 + i * g_pitch + (g_pitch - 10) / 2;
        const uint32_t r = g_rows[i];
        switch (r) {
        case ROW_MOVIE: {
            text(77, y, string(STRING_ROWS + 3u), BRIGHT, false);
            text(181, y, string(0xDCu + rd8(MOVIE)), BRIGHT, true);
            if (!(ps1_mem_read16(NULL, data + MOVIES_SEEN) & 0xFFFEu)) break;
            const bool lit = (int32_t)rd32(ARROW_BLINK) % 0x32 < 0x23;
            if (lit || rd32(ARROW_LEFT_TIME) < 0x10u) text(115, y, ARROW_LEFT, BRIGHT, false);
            if (lit || rd32(ARROW_RIGHT_TIME) < 0x10u) text(248, y, ARROW_RIGHT, BRIGHT, false);
            break;
        }
        case ROW_SOUND:
            text(75, y, string(STRING_ROWS + 4u), BRIGHT, false);
            draw_switch(172, 219, y, STRING_ROWS + 5u, STRING_ROWS + 6u, on & 1u);
            break;
        case ROW_HANDICAP1: case ROW_HANDICAP2:
            CALL(FN_TEXT_PLAYER, 75, (uint32_t)y, string(STRING_ROWS + 7u), SPACE, string(STRING_ROWS + (r == ROW_HANDICAP1 ? 8u : 9u)), BRIGHT, 0, 0);
            draw_switch(179, 231, y, STRING_ROWS + 10u, STRING_ROWS + 11u, on & switch_bit(r));
            break;
        case ROW_MIRROR:
            text(75, y, string(STRING_ROWS + 12u), BRIGHT, false);
            draw_switch(179, 231, y, STRING_ROWS + 10u, STRING_ROWS + 11u, on & 2u);
            break;
        case ROW_RETURN:   text(160, y, string(STRING_ROWS + 13u), BRIGHT, true); break;
        case ROW_GRAPHICS: text(160, y, encode("GRAPHICS SET-UP"), BRIGHT, true); break;
        default:           text(160, y, string(STRING_ROWS + r), BRIGHT, true); break;
        }
    }
    if (row == ROW_GRAPHICS) {
        text(160, 196, encode("Change the resolution, the format"), BRIGHT, true);
        text(160, 211, encode("and the quality of the picture."), BRIGHT, true);
    } else {
        text(160, 196, string(ps1_mem_read16(NULL, HELP + row * 4u)), BRIGHT, true);
        text(160, 211, string(ps1_mem_read16(NULL, HELP + row * 4u + 2u)), BRIGHT, true);
    }

    for (int i = 0; i < g_row_count; i++) quad(66, 49 + i * g_pitch, 266, 48 + (i + 1) * g_pitch, 0x11, 0x11, 0x44);
    for (int i = 0; i < 9; i++) {
        show_widget(WIDGET_ROW + (uint32_t)i, true);
        move_widget(WIDGET_ROW + (uint32_t)i, 50, 49 + i * g_pitch);
    }
    if (g_row_count == 10) {                    /* one more than the game has widgets for */
        move_widget(WIDGET_ROW, 50, 49 + 9 * g_pitch);
        CALL(FN_WIDGET, widget(WIDGET_ROW));
        move_widget(WIDGET_ROW, 50, 49);
    }
    CALL(FN_WINDOW, 0, 27, 193, 292, 224, 0);
}

/* -------------------------------------------------------- Graphics Set-up -- */

enum { LIST_PITCH = 14, LIST_LEFT = 44, LIST_RIGHT = 284, VALUE_X = 232, VALUE_HALF = 36 };

/* The same list from OPTIONS and from the pause of a race. The pause leaves out the last
 * settings, which are not about the picture: controller, drive, racers and courses. */
typedef struct {
    int count, per_page;                        /* the first settings, in the order of setting_t */
    int top;                                    /* of the rows; the title is above them */
    const char *back;
} list_t;
static const list_t IN_OPTIONS = { SETTING_COUNT, 10, 38, "RETURN TO OPTIONS" };
static const list_t IN_PAUSE = { SETTING_ANALOG, 6, 96, "RETURN TO THE RACE MENU" };   /* low: the race stays in sight */

static int pages(const list_t *list) { return (list->count + list->per_page - 1) / list->per_page; }

static void graphics_input(const list_t *list, uint32_t pad) {
    if ((pad & PAD_CIRCLE) || ((pad & PAD_CROSS) && g_choice == list->count)) {
        sound(pad & PAD_CROSS ? SOUND_CHOOSE : SOUND_BACK);
        g_open = false;
        return;
    }
    if (pad & (PAD_UP | PAD_DOWN)) {
        g_choice = (g_choice + (pad & PAD_UP ? list->count : 1)) % (list->count + 1);
        sound(SOUND_MOVE);
    } else if (pad & (PAD_L1 | PAD_R1)) {
        g_page = (g_page + (pad & PAD_L1 ? pages(list) - 1 : 1)) % pages(list);
        g_choice = g_page * list->per_page;
        sound(SOUND_MOVE);
    } else if ((pad & (PAD_LEFT | PAD_RIGHT | PAD_CROSS)) && g_choice < list->count && setting_available((setting_t)g_choice)) {
        const setting_t s = (setting_t)g_choice;
        const int n = setting_values(s);
        setting_choose(s, (setting_get(s) + (pad & PAD_LEFT ? n - 1 : 1)) % n);
        sound(SOUND_MOVE);
    }
    if (g_choice < list->count) g_page = g_choice / list->per_page;     /* the last row is on every page */
}

/* What is drawn first is in front. Returns the height of the chosen row. */
static int draw_graphics(const list_t *list) {
    const uint32_t plain = color("888"), lit = color("996"), dim = color("555");
    const int first = g_page * list->per_page, left = list->count - first, rows = left < list->per_page ? left : list->per_page;
    int chosen_y = list->top;

    const char page[] = { 'L', '1', '/', 'R', '1', ' ', ' ', (char)('1' + g_page), '/', (char)('0' + pages(list)), 0 };
    text(LIST_LEFT + 6, list->top - 20, encode("GRAPHICS SET-UP"), plain, false);
    text(LIST_RIGHT - 40, list->top - 20, encode(page), plain, true);
    for (int row = 0; row <= rows; row++) {
        const int i = row < rows ? first + row : list->count, y = list->top + row * LIST_PITCH;
        const bool chosen = i == g_choice;
        if (chosen) chosen_y = y;
        if (i == list->count) {
            text((LIST_LEFT + LIST_RIGHT) / 2, y + 1, encode(list->back), chosen ? lit : plain, true);
        } else {
            const setting_info_t *info = setting_info((setting_t)i);
            const bool usable = setting_available((setting_t)i);
            text(LIST_LEFT + 6, y + 1, encode(info->label), !usable ? dim : chosen ? lit : plain, false);
            text(VALUE_X, y + 1, encode(usable ? info->value[setting_get((setting_t)i)] : "N/A"), !usable ? dim : chosen ? lit : plain, true);
            if (chosen && usable) {
                text(VALUE_X - VALUE_HALF - 6, y + 1, symbol(SYMBOL_LEFT), lit, false);
                text(VALUE_X + VALUE_HALF - 4, y + 1, symbol(SYMBOL_RIGHT), lit, false);
            }
        }
    }

    const bool usable = g_choice == list->count || setting_available((setting_t)g_choice);
    static const char *const BACK[2] = { "The choices are saved", "in settings.ini." }, *const NO_GL[2] = { "Not available: this computer", "has no OpenGL 3.3." };
    const char *const *help = !usable ? NO_GL : g_choice == list->count ? BACK : setting_info((setting_t)g_choice)->help;
    text(160, 196, encode(help[0]), plain, true);
    text(160, 211, encode(help[1]), plain, true);
    return chosen_y;
}

static void draw_in_options(void) {
    const list_t *list = &IN_OPTIONS;
    for (uint32_t i = WIDGET_ROW; i <= WIDGET_TITLE; i++) show_widget(i, false);
    show_widget(WIDGET_CURSOR, true);
    const int chosen_y = draw_graphics(list), left = list->count - g_page * list->per_page;
    move_widget(WIDGET_CURSOR, 20, chosen_y - 11);
    for (int row = 0, y = list->top; row <= (left < list->per_page ? left : list->per_page); row++, y += LIST_PITCH) {
        if (y == chosen_y) quad(LIST_LEFT, y, LIST_RIGHT, y + LIST_PITCH - 1, 0x20, 0x48, 0xB0);
        else quad(LIST_LEFT, y, LIST_RIGHT, y + LIST_PITCH - 1, 0x0C, 0x0C, 0x38);
    }
    CALL(FN_WINDOW, 0, 27, 193, 292, 224, 0);
    CALL(FN_WINDOW, 0, LIST_LEFT, list->top - 24, LIST_RIGHT, list->top - 5, 0);
}

/* -------------------------------------------------------------------- hook -- */

bool ps1_graphics_menu(uint8_t *rdram, void *context, uint32_t screen) {
    ps1_unlock_menu(screen);
    keep_font();
    if (screen != FN_OPTIONS) {
        g_open = false;
        return ps1_racers_results(rdram, context, screen);
    }
    ps1_menu_begin(rdram, context);
    const recomp_context_t saved = *g_cpu;
    const bool all = rd8(MIRROR_UNLOCKED) != 0 || ps1_unlock_enabled();
    g_rows = all ? ROWS_ALL : ROWS_LOCKED;
    g_row_count = all ? 10 : 9;
    g_pitch = all ? 14 : 16;

    CALL0(FN_READ_PADS);
    switch (rd8(SCREEN_STEP)) {                 /* the steps of FN_OPTIONS */
    case 0:
        CALL(FN_FADE_IN, 1);
        if (!(CALL0(FN_IS_FADING) & 0xFFu)) go_to_step(1);
        break;
    case 1:
        if (g_open) graphics_input(&IN_OPTIONS, pressed()); else options_input();
        break;
    case 2:
        CALL(FN_FADE_OUT, 0x40, 0xF);
        go_to_step(3);
        /* fall through */
    default:
        if (CALL0(FN_IS_FADING) & 0xFFu) break;
        CALL(FN_FADE_IN, 0);
        CALL(FN_NEXT_SCREEN, SCREEN_END);
        break;
    }
    if (g_open) draw_in_options(); else draw_options();
    *g_cpu = saved;
    return true;
}

/* ------------------------------------------------------- pause of a race -- */

/* A menu of a race is an array of up to 16 pages of 16 bytes: number of rows, what each one
 * does (0x80 + page to go to, otherwise the answer), layout, texts. */
enum {
    PAGES_SIZE = 16 * 16, PAGE_ACTION = 1, PAGE_LAYOUT = 8, PAGE_TEXTS = 12,
    LAYOUT_ITEM = 4, LAYOUT_Y = 2, LAYOUT_KIND = 3, LAYOUT_END = 0xEA,
    TEXT_ITEM = 12, TEXT_POINTER = 4,
    KIND_GAME_FONT = 0xCB,                      /* the text is like those of encode(); other kinds: one byte per letter */
    STATE_WORKING = 0x800000, STATE_ANSWER = 0x400000,
    ACTION_CONTINUE = 0, ACTION_GRAPHICS = 0x3E,

    FN_MENU_OPEN = 0x80030784, FN_MENU_STEP = 0x800308C0,       /* (menu, state), return the state */
    PAUSE_OPENED = 0x80030F4C,                  /* where func_80030A6C calls FN_MENU_OPEN for the pause */
    FN_MENU_PADS = 0x80030178,                  /* buttons just pressed by who paused */
    PAUSE_LABEL_PTR = 0x8007B014, PAUSE_LABELS = 3,             /* widgets: "P1 PAUSE" */

    PAUSE_PAGES = 0x80009000,                   /* kernel RAM that nobody uses */
    PAUSE_LAYOUT = PAUSE_PAGES + PAGES_SIZE, PAUSE_TEXTS = PAUSE_LAYOUT + 0x40, PAUSE_STRING = PAUSE_TEXTS + 0x100
};

static uint32_t g_pause_menu = 0;               /* of the game: PAUSE_PAGES is in its place */

uint32_t ps1_pause_menu_pages(uint32_t menu, uint32_t caller) {
    if (caller != PAUSE_OPENED) return menu;
    g_open = false;
    g_pause_menu = 0;
    const uint32_t rows = rd8(menu);
    if (rows < 2u || rows > 6u || rd8(menu + PAGE_ACTION) != ACTION_CONTINUE) return menu;      /* a question, not the pause */
    for (uint32_t i = 0; i < PAGES_SIZE; i += 4u) ps1_mem_write32(NULL, PAUSE_PAGES + i, rd32(menu + i));
    const uint32_t layout = rd32(menu + PAGE_LAYOUT), texts = rd32(menu + PAGE_TEXTS), last = layout + (rows - 1u) * LAYOUT_ITEM;
    const uint32_t kind = rd8(last + LAYOUT_KIND), pitch = rd8(last + LAYOUT_Y) - rd8(last - LAYOUT_ITEM + LAYOUT_Y);

    /* one more row after the last, and all of them half a row higher */
    for (uint32_t from = 0, to = 0; ; from++, to++) {
        for (uint32_t i = 0; i < LAYOUT_ITEM; i += 4u) ps1_mem_write32(NULL, PAUSE_LAYOUT + to * LAYOUT_ITEM + i, rd32(layout + from * LAYOUT_ITEM + i));
        for (uint32_t i = 0; i < TEXT_ITEM; i += 4u) ps1_mem_write32(NULL, PAUSE_TEXTS + to * TEXT_ITEM + i, rd32(texts + from * TEXT_ITEM + i));
        if (rd8(layout + from * LAYOUT_ITEM + LAYOUT_KIND) == LAYOUT_END) break;
        const uint32_t y = PAUSE_LAYOUT + to * LAYOUT_ITEM + LAYOUT_Y;
        if (from < rows) ps1_mem_write8(NULL, y, (uint8_t)(rd8(y) - pitch / 2u));
        if (from != rows - 1u) continue;
        to++;
        ps1_mem_write32(NULL, PAUSE_LAYOUT + to * LAYOUT_ITEM, rd32(last));
        ps1_mem_write8(NULL, y + LAYOUT_ITEM, (uint8_t)(rd8(y) + pitch));
        ps1_mem_write32(NULL, PAUSE_TEXTS + to * TEXT_ITEM, 1);
        ps1_mem_write32(NULL, PAUSE_TEXTS + to * TEXT_ITEM + TEXT_POINTER, PAUSE_STRING);
    }
    if (kind == KIND_GAME_FONT) {
        g_text = PAUSE_STRING;
        encode("Graphics");
    } else {
        for (uint32_t i = 0; i < 9u; i++) {
            const char c = "Graphics"[i];
            ps1_mem_write8(NULL, PAUSE_STRING + i, (uint8_t)(!c ? 0 : c >= 'a' ? c - 'a' + 0x41 : c - 'A' + 0x5B));
        }
    }
    ps1_mem_write8(NULL, PAUSE_PAGES, (uint8_t)(rows + 1u));
    ps1_mem_write8(NULL, PAUSE_PAGES + PAGE_ACTION + rows, ACTION_GRAPHICS);
    ps1_mem_write32(NULL, PAUSE_PAGES + PAGE_LAYOUT, PAUSE_LAYOUT);
    ps1_mem_write32(NULL, PAUSE_PAGES + PAGE_TEXTS, PAUSE_TEXTS);
    g_pause_menu = menu;
    return PAUSE_PAGES;
}

static void show_pause_label(bool on) {
    for (uint32_t i = 0; i < PAUSE_LABELS; i++) CALL(FN_WIDGET_SHOW, rd32(PAUSE_LABEL_PTR) + i * WIDGET_SIZE, on);
}

void ps1_pause_menu_step(uint8_t *rdram, void *context) {
    recomp_context_t *ctx = context;
    const recomp_context_t saved = *ctx;
    g_ram = rdram;
    g_cpu = ctx;
    const uint32_t menu = saved.r4 == g_pause_menu ? (uint32_t)PAUSE_PAGES : saved.r4;
    uint32_t state;
    if (!g_open) {
        state = CALL(FN_MENU_STEP, menu, saved.r5);
        if (state == (STATE_ANSWER | ACTION_GRAPHICS)) {
            open_graphics();
            if (g_have_font) send_race_font();
            state = STATE_WORKING;
        }
    } else {
        graphics_input(&IN_PAUSE, CALL0(FN_MENU_PADS));
        state = STATE_WORKING;
        if (!g_open) {
            show_pause_label(true);
            state = CALL(FN_MENU_OPEN, menu, STATE_WORKING) | (rd8(menu) - 1u);
        }
    }
    *ctx = saved;
    ctx->r2 = state;
}

void ps1_pause_menu_draw(uint8_t *rdram, void *context) {
    if (!g_open) return;
    recomp_context_t *ctx = context;
    const recomp_context_t saved = *ctx;
    g_ram = rdram;
    g_cpu = ctx;
    g_text = SCRATCH;
    show_pause_label(false);                    /* it blinks: the game shows it again */
    g_race_font = g_have_font;
    const int y = draw_graphics(&IN_PAUSE);
    g_race_font = false;
    CALL(FN_WINDOW, 0, LIST_LEFT, (uint32_t)y, LIST_RIGHT, (uint32_t)(y + LIST_PITCH - 1), 0);
    CALL(FN_WINDOW, 0, 27, (uint32_t)(IN_PAUSE.top - 24), 292, 226, 0);
    *ctx = saved;
}
