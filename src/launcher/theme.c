#include "theme.h"
#include <dwmapi.h>
#include <gdiplus.h>

static ULONG_PTR g_gdiplus;
static UINT      g_dpi = 96;
static HFONT     g_font[FONT_COUNT];

void theme_start(void) {
    const GdiplusStartupInput input = { .GdiplusVersion = 1 };
    GdiplusStartup(&g_gdiplus, &input, NULL);
}

void theme_stop(void) {
    for (int i = 0; i < FONT_COUNT; i++) if (g_font[i]) DeleteObject(g_font[i]);
    GdiplusShutdown(g_gdiplus);
}

void theme_window(HWND window) {
    const DWORD dark = 20, dark_before_20h1 = 19, caption = 35;     /* DWMWA_... */
    const BOOL on = TRUE;
    const COLORREF color = COLOR_BACK;
    if (FAILED(DwmSetWindowAttribute(window, dark, &on, sizeof(on))))
        DwmSetWindowAttribute(window, dark_before_20h1, &on, sizeof(on));
    DwmSetWindowAttribute(window, caption, &color, sizeof(color));  /* Windows 11 only */
}

int   theme_px(int pixels)    { return MulDiv(pixels, (int)g_dpi, 96); }
HFONT theme_font(FontId id)   { return g_font[id]; }

void theme_set_dpi(UINT dpi) {
    static const struct { int height, weight; } FONT[FONT_COUNT] = {
        [FONT_TITLE] = { 26, FW_SEMIBOLD }, [FONT_PLAY]  = { 17, FW_BOLD },
        [FONT_TEXT]  = { 14, FW_NORMAL },   [FONT_BOLD]  = { 14, FW_SEMIBOLD },
        [FONT_SMALL] = { 12, FW_NORMAL }
    };
    g_dpi = dpi;
    for (int i = 0; i < FONT_COUNT; i++) {
        if (g_font[i]) DeleteObject(g_font[i]);
        g_font[i] = CreateFontW(-theme_px(FONT[i].height), 0, 0, 0, FONT[i].weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
}

/* ------------------------------------------------------------------ shapes -- */

static ARGB argb(COLORREF c) {
    return 0xFF000000u | (ARGB)GetRValue(c) << 16 | (ARGB)GetGValue(c) << 8 | GetBValue(c);
}

static GpGraphics *smooth_graphics(HDC dc) {
    GpGraphics *g = NULL;
    GdipCreateFromHDC(dc, &g);
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    return g;
}

void theme_fill_round(HDC dc, const RECT *r, int radius, COLORREF fill, COLORREF border) {
    const REAL x = (REAL)r->left, y = (REAL)r->top, d = (REAL)theme_px(radius) * 2;
    const REAL w = (REAL)(r->right - r->left) - 1, h = (REAL)(r->bottom - r->top) - 1;
    GpGraphics *g = smooth_graphics(dc);
    GpPath *path = NULL;
    GpSolidFill *brush = NULL;
    GpPen *pen = NULL;
    GdipCreatePath(FillModeAlternate, &path);
    GdipAddPathArc(path, x, y, d, d, 180, 90);
    GdipAddPathArc(path, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(path, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(path);
    GdipCreateSolidFill(argb(fill), &brush);
    GdipCreatePen1(argb(border), 1, UnitPixel, &pen);
    GdipFillPath(g, (GpBrush *)brush, path);
    GdipDrawPath(g, pen, path);
    GdipDeletePen(pen);
    GdipDeleteBrush((GpBrush *)brush);
    GdipDeletePath(path);
    GdipDeleteGraphics(g);
}

void theme_dot(HDC dc, const RECT *r, COLORREF color) {
    GpGraphics *g = smooth_graphics(dc);
    GpSolidFill *brush = NULL;
    GdipCreateSolidFill(argb(color), &brush);
    GdipFillEllipse(g, (GpBrush *)brush, (REAL)r->left, (REAL)r->top, (REAL)(r->right - r->left), (REAL)(r->bottom - r->top));
    GdipDeleteBrush((GpBrush *)brush);
    GdipDeleteGraphics(g);
}

static void check_mark(HDC dc, const RECT *box, COLORREF color) {
    const REAL x = (REAL)box->left, y = (REAL)box->top, s = (REAL)(box->right - box->left);
    const GpPointF line[3] = { { x + s * 0.24f, y + s * 0.50f }, { x + s * 0.42f, y + s * 0.68f }, { x + s * 0.74f, y + s * 0.30f } };
    GpGraphics *g = smooth_graphics(dc);
    GpPen *pen = NULL;
    GdipCreatePen1(argb(color), (REAL)theme_px(2), UnitPixel, &pen);
    GdipDrawLines(g, pen, line, 3);
    GdipDeletePen(pen);
    GdipDeleteGraphics(g);
}

/* ----------------------------------------------------------------- buttons -- */

static void fill(HDC dc, const RECT *r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, r, GetStockObject(DC_BRUSH));
}

static void paint(HDC dc, const NMCUSTOMDRAW *draw, Look look, COLORREF back, RECT r) {
    HWND button = draw->hdr.hwndFrom;
    const bool enabled = IsWindowEnabled(button);
    const bool hot = enabled && (draw->uItemState & CDIS_HOT), down = enabled && (draw->uItemState & CDIS_SELECTED);
    const bool on = SendMessageW(button, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool focus = GetFocus() == button && !(SendMessageW(button, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
    COLORREF body = back, border = back, text = enabled ? COLOR_TEXT : COLOR_MUTED;
    int radius = 6;
    UINT align = DT_CENTER;
    wchar_t caption[64];
    GetWindowTextW(button, caption, ARRAYSIZE(caption));

    fill(dc, &r, back);
    switch (look) {
    case LOOK_BUTTON:
        body = down ? COLOR_FIELD : hot ? COLOR_HOVER : COLOR_BUTTON;
        border = COLOR_BORDER;
        break;
    case LOOK_PLAY:
        radius = 8;
        body = border = !enabled ? COLOR_BUTTON : hot && !down ? COLOR_ACCENT2 : COLOR_ACCENT;
        if (enabled) text = COLOR_BACK;
        break;
    case LOOK_SEGMENT:
        radius = 4;
        if (on) { body = COLOR_HOVER; border = COLOR_HOVER; text = COLOR_ACCENT; }
        else if (!hot) text = COLOR_MUTED;
        break;
    case LOOK_CHECK: {
        const int side = theme_px(18), top = (r.top + r.bottom - side) / 2;
        const RECT box = { r.left + theme_px(3), top, r.left + theme_px(3) + side, top + side };
        theme_fill_round(dc, &box, 4, on ? COLOR_ACCENT : COLOR_FIELD, on ? COLOR_ACCENT : hot ? COLOR_MUTED : COLOR_BORDER);
        if (on) check_mark(dc, &box, COLOR_BACK);
        align = DT_LEFT;
        break;
    }
    }
    if (focus) border = look == LOOK_PLAY ? COLOR_TEXT : COLOR_ACCENT;
    if (look != LOOK_CHECK) theme_fill_round(dc, &r, radius, body, border);
    else if (focus) { SetDCBrushColor(dc, border); FrameRect(dc, &r, GetStockObject(DC_BRUSH)); }

    if (look == LOOK_CHECK) r.left += theme_px(29);
    SelectObject(dc, theme_font(look == LOOK_PLAY ? FONT_PLAY : on && look == LOOK_SEGMENT ? FONT_BOLD : FONT_TEXT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    DrawTextW(dc, caption, -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

LRESULT theme_draw_button(const NMCUSTOMDRAW *draw, Look look, COLORREF back) {
    if (draw->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    const RECT *r = &draw->rc;
    const int w = r->right - r->left, h = r->bottom - r->top;
    HDC dc = CreateCompatibleDC(draw->hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(draw->hdc, w, h);
    const int saved = SaveDC(dc);
    SelectObject(dc, bitmap);
    paint(dc, draw, look, back, (RECT){ 0, 0, w, h });
    BitBlt(draw->hdc, r->left, r->top, w, h, dc, 0, 0, SRCCOPY);
    RestoreDC(dc, saved);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return CDRF_SKIPDEFAULT;
}
