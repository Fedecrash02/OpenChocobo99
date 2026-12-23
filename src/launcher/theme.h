#ifndef THEME_H
#define THEME_H
/* Look of the launcher: colours, fonts, rounded shapes and the drawing of its buttons.
 * Every measure is in pixels at 96 dpi; theme_px() makes it right for the screen. */
#include <stdbool.h>
#include <windows.h>
#include <commctrl.h>

#define COLOR_BACK    RGB(0x16, 0x19, 0x22)
#define COLOR_CARD    RGB(0x1E, 0x22, 0x30)
#define COLOR_FIELD   RGB(0x12, 0x15, 0x1D)
#define COLOR_BORDER  RGB(0x2F, 0x35, 0x48)
#define COLOR_BUTTON  RGB(0x2A, 0x30, 0x42)
#define COLOR_HOVER   RGB(0x35, 0x3C, 0x52)
#define COLOR_TEXT    RGB(0xE8, 0xEA, 0xF0)
#define COLOR_MUTED   RGB(0x9A, 0xA2, 0xB5)
#define COLOR_ACCENT  RGB(0xF5, 0xB9, 0x42)
#define COLOR_ACCENT2 RGB(0xFF, 0xCB, 0x62)
#define COLOR_OK      RGB(0x5C, 0xD6, 0x8A)
#define COLOR_ERROR   RGB(0xFF, 0x7B, 0x72)

typedef enum { FONT_TITLE, FONT_PLAY, FONT_TEXT, FONT_BOLD, FONT_SMALL, FONT_COUNT } FontId;

typedef enum {
    LOOK_BUTTON,        /* Browse..., Open Folder */
    LOOK_PLAY,
    LOOK_SEGMENT,       /* one of the values of an option, side by side in a frame */
    LOOK_CHECK
} Look;

void  theme_start(void);
void  theme_stop(void);
void  theme_window(HWND window);        /* dark title bar */
void  theme_set_dpi(UINT dpi);          /* makes the fonts again */
int   theme_px(int pixels);
HFONT theme_font(FontId id);

void theme_fill_round(HDC dc, const RECT *r, int radius, COLORREF fill, COLORREF border);
void theme_dot(HDC dc, const RECT *r, COLORREF color);

/* Answer to NM_CUSTOMDRAW of a button; back is the colour that surrounds it. */
LRESULT theme_draw_button(const NMCUSTOMDRAW *draw, Look look, COLORREF back);

#endif
