/* Launcher of the port: choose the disc image, change the main options, play.
 *
 * It starts chocobo-racing.exe from its own folder with the disc image on the command
 * line. The options are those of settings.ini, the same file that OPTIONS > GRAPHICS
 * SET-UP writes (settings_file.c). */
#include "disc_check.h"
#include "settings.h"
#include "theme.h"
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_GAME_EXIT (WM_APP + 3)       /* wParam: exit code */
#define CLIENT_W 560
#define CLIENT_H 444
#define SLUS     "SLUS_008.44"

/* ------------------------------------------------------------------ layout -- */

enum {
    ID_PLAY = IDOK,                     /* Enter presses it */
    ID_TITLE = 100, ID_SUBTITLE, ID_FILE_LABEL, ID_PATH, ID_STATUS, ID_DETAIL, ID_LABEL, ID_NOTE,
    ID_BROWSE, ID_FOLDER,
    ID_OPTION = 200                     /* + setting * 8 + value */
};

typedef struct { int x, y, w, h; } Box;

static const Box ICON     = { 22, 12, 60, 60 };
static const Box CARD[2]  = { { 20, 84, 520, 134 }, { 20, 228, 520, 148 } };
static const Box FIELD    = { 36, 118, 396, 32 };
static const Box DOT      = { 38, 164, 9, 9 };
static const Box PROGRESS = { 36, 211, 488, 3 };

typedef struct { setting_t setting; const wchar_t *label; int label_x; Box box; const char *order; } Segments;
static const Segments SEGMENTS[] = {
    { SETTING_ASPECT, L"Aspect Ratio", 36,  { 132, 242, 140, 30 }, "120" },
    { SETTING_FPS,    L"FPS",          300, { 384, 242, 140, 30 }, "10" },
    { SETTING_SCALE,  L"Render Scale", 36,  { 132, 278, 392, 30 }, "3210" },
    { SETTING_UNLOCK, L"Unlock All",   36,  { 132, 314, 140, 30 }, "01" },
};
static const Box FULLSCREEN = { 297, 314, 108, 30 };

typedef struct { HWND window; Box box; FontId font; } Control;
static Control g_control[48];
static int     g_controls;

/* ------------------------------------------------------------------- state -- */

static HWND       g_window;
static HICON      g_icon;
static wchar_t    g_folder[MAX_PATH];       /* of the launcher, without the last \ */
static wchar_t    g_disc[MAX_PATH * 4];
static DiscResult g_result;
static WPARAM     g_check;                  /* the one in progress */
static int        g_progress;
static wchar_t    g_failure[160];           /* the game could not start or stopped with an error */

static RECT scaled(Box b) {
    return (RECT){ theme_px(b.x), theme_px(b.y), theme_px(b.x + b.w), theme_px(b.y + b.h) };
}

static void in_folder(wchar_t *path, size_t size, const wchar_t *name) {
    swprintf(path, size, L"%ls\\%ls", g_folder, name);
}

/* What the game writes: the same folder, or the one that RecompLauncher keeps for it. */
static void in_data(wchar_t *path, size_t size, const wchar_t *name) {
    wchar_t data[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", data, ARRAYSIZE(data));
    if (n && n < ARRAYSIZE(data)) swprintf(path, size, L"%ls\\%ls", data, name);
    else in_folder(path, size, name);
}

/* ---------------------------------------------------------------- settings -- */

static const char *settings_path(void) {
    static char path[MAX_PATH * 3];
    wchar_t wide[MAX_PATH + 32];
    in_data(wide, ARRAYSIZE(wide), L"settings.ini");
    WideCharToMultiByte(CP_ACP, 0, wide, -1, path, sizeof(path), NULL, NULL);
    return path;
}

static int option_id(setting_t s, int value) { return ID_OPTION + (int)s * 8 + value; }

static void show_settings(void) {
    int value[SETTING_COUNT];
    settings_file_read(settings_path(), value);
    for (size_t i = 0; i < ARRAYSIZE(SEGMENTS); i++) {
        const setting_t s = SEGMENTS[i].setting;
        for (int v = 0; v < setting_values(s); v++)
            CheckDlgButton(g_window, option_id(s, v), v == value[s] ? BST_CHECKED : BST_UNCHECKED);
    }
    CheckDlgButton(g_window, option_id(SETTING_FULLSCREEN, 0), value[SETTING_FULLSCREEN] ? BST_CHECKED : BST_UNCHECKED);
}

/* The other options stay as they are in the file. */
static void change_setting(int id) {
    const setting_t s = (setting_t)((id - ID_OPTION) / 8);
    const int v = s == SETTING_FULLSCREEN ? IsDlgButtonChecked(g_window, id) == BST_CHECKED : (id - ID_OPTION) % 8;
    int value[SETTING_COUNT];
    settings_file_read(settings_path(), value);
    if (value[s] == v) return;
    value[s] = v;
    if (settings_file_write(settings_path(), value)) return;
    MessageBoxW(g_window, L"settings.ini cannot be written in this folder.\nMove the game to a folder of yours, such as Documents.",
                L"Chocobo Racing", MB_ICONWARNING);
    show_settings();
}

/* -------------------------------------------------------------------- disc -- */

static COLORREF status_color(void) {
    if (g_failure[0]) return COLOR_ERROR;
    switch (g_result.state) {
    case DISC_NONE:
    case DISC_CHECKING: return COLOR_ACCENT;
    case DISC_OK:       return COLOR_OK;
    default:            return COLOR_ERROR;
    }
}

static void show_disc(void) {
    wchar_t status[200] = L"", detail[256] = L"";
    const bool same_program = strcmp(g_result.program, SLUS) == 0;
    switch (g_result.state) {
    case DISC_NONE:
        lstrcpyW(status, L"Choose your .bin of Chocobo Racing, USA version");
        lstrcpyW(detail, L"Press Browse... or drop the file on this window.");
        break;
    case DISC_CHECKING:
        lstrcpyW(status, L"Verifying...");
        break;
    case DISC_OK:
        lstrcpyW(status, L"Verified: Chocobo Racing, USA (SLUS-008.44)");
        swprintf(detail, ARRAYSIZE(detail), L"Game program MD5: %hs", g_result.md5);
        break;
    case DISC_WRONG:
        if (same_program) lstrcpyW(status, L"The game program on this disc was modified");
        else swprintf(status, ARRAYSIZE(status), L"Wrong disc: this is %hs, not SLUS_008.44", g_result.program);
        swprintf(detail, ARRAYSIZE(detail), L"MD5 found:\t%hs\nMD5 expected:\t" DISC_EXPECTED_MD5, g_result.md5);
        break;
    case DISC_INCOMPLETE:
        lstrcpyW(status, L"Incomplete file: the end of the disc is missing");
        break;
    case DISC_NOT_A_DISC:
        lstrcpyW(status, L"This is not a PlayStation disc image");
        lstrcpyW(detail, L"The .bin file is needed: raw data, 2352 bytes per sector.");
        break;
    case DISC_CANNOT_OPEN:
        lstrcpyW(status, L"The file cannot be opened: moved, deleted or in use");
        break;
    }
    SetDlgItemTextW(g_window, ID_PATH, g_disc[0] ? g_disc : L"No file selected");
    SetDlgItemTextW(g_window, ID_STATUS, g_failure[0] ? g_failure : status);
    SetDlgItemTextW(g_window, ID_DETAIL, detail);
    EnableWindow(GetDlgItem(g_window, ID_PLAY), g_result.state == DISC_OK);
    const RECT card = scaled(CARD[0]);
    InvalidateRect(g_window, &card, TRUE);
}

static void set_disc(const wchar_t *path) {
    lstrcpynW(g_disc, path, ARRAYSIZE(g_disc));
    g_failure[0] = L'\0';
    g_progress = 0;
    memset(&g_result, 0, sizeof(g_result));
    if (!disc_cache_find(g_disc, &g_result)) {
        g_result.state = DISC_CHECKING;
        g_check = disc_check_start(g_window, g_disc);
    } else g_check = 0;
    show_disc();
}

static void disc_done(DiscResult *r) {
    g_result = *r;
    free(r);
    if (g_result.state == DISC_OK || g_result.state == DISC_WRONG) disc_cache_store(g_disc, &g_result);
    show_disc();
}

static void browse(void) {
    wchar_t path[ARRAYSIZE(g_disc)] = L"";
    OPENFILENAMEW open = {
        .lStructSize = sizeof(open), .hwndOwner = g_window, .lpstrFile = path, .nMaxFile = ARRAYSIZE(path),
        .lpstrFilter = L"Disc image (*.bin)\0*.bin\0All files\0*.*\0",
        .lpstrTitle = L"Chocobo Racing (USA) disc image",
        .Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR
    };
    if (GetOpenFileNameW(&open)) set_disc(path);
}

static void dropped(HDROP drop) {
    wchar_t path[ARRAYSIZE(g_disc)];
    if (DragQueryFileW(drop, 0, path, ARRAYSIZE(path))) set_disc(path);
    DragFinish(drop);
}

/* -------------------------------------------------------------------- game -- */

static DWORD WINAPI wait_thread(void *process) {
    DWORD code = 1;
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    PostMessageW(g_window, WM_GAME_EXIT, code, 0);
    return 0;
}

static void fail(const wchar_t *text) {
    lstrcpynW(g_failure, text, ARRAYSIZE(g_failure));
    show_disc();
}

/* The game writes its messages to logs\game.log, only those of the last run. */
static void play(void) {
    DiscResult now = {0};
    if (g_result.state != DISC_OK) return;
    if (!disc_cache_find(g_disc, &now)) { set_disc(g_disc); return; }   /* changed or gone since */

    wchar_t exe[MAX_PATH + 32], log[MAX_PATH + 32], command[ARRAYSIZE(g_disc) + MAX_PATH + 64];
    in_folder(exe, ARRAYSIZE(exe), L"chocobo-racing.exe");
    in_data(log, ARRAYSIZE(log), L"logs");
    CreateDirectoryW(log, NULL);
    in_data(log, ARRAYSIZE(log), L"logs\\game.log");
    swprintf(command, ARRAYSIZE(command), L"\"%ls\" --disc \"%ls\"", exe, g_disc);

    SECURITY_ATTRIBUTES inherit = { .nLength = sizeof(inherit), .bInheritHandle = TRUE };
    HANDLE out = CreateFileW(log, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOW start = { .cb = sizeof(start) };
    if (out != INVALID_HANDLE_VALUE) {
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = start.hStdError = out;
    }
    PROCESS_INFORMATION game;
    const BOOL started = CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_folder, &start, &game);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!started) { fail(L"chocobo-racing.exe is missing: keep it next to the launcher"); return; }

    AllowSetForegroundWindow(game.dwProcessId);
    CloseHandle(game.hThread);
    ShowWindow(g_window, SW_HIDE);
    HANDLE wait = CreateThread(NULL, 0, wait_thread, game.hProcess, 0, NULL);
    if (wait) CloseHandle(wait);
    else DestroyWindow(g_window);
}

static void game_exit(DWORD code) {
    if (code == 0) { DestroyWindow(g_window); return; }
    wchar_t text[ARRAYSIZE(g_failure)];
    swprintf(text, ARRAYSIZE(text), L"The game stopped with error 0x%lX: see logs\\game.log", code);
    show_settings();
    fail(text);
    ShowWindow(g_window, SW_SHOW);
    SetForegroundWindow(g_window);
}

/* ------------------------------------------------------------------ window -- */

static void add(const wchar_t *class_name, const wchar_t *text, DWORD style, int id, Box box, FontId font) {
    HWND w = CreateWindowExW(0, class_name, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, g_window,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    g_control[g_controls++] = (Control){ w, box, font };
}

static void add_text(const wchar_t *text, DWORD style, int id, Box box, FontId font) {
    add(L"STATIC", text, SS_NOPREFIX | style, id, box, font);
}

static void create_controls(void) {
    add_text(L"Chocobo Racing", 0, ID_TITLE, (Box){ 94, 14, 440, 34 }, FONT_TITLE);
    add_text(L"Native PC Port \u2014 SLUS-008.44", 0, ID_SUBTITLE, (Box){ 95, 49, 440, 20 }, FONT_TEXT);

    add_text(L"Game File (.bin)", 0, ID_FILE_LABEL, (Box){ 36, 94, 300, 20 }, FONT_BOLD);
    add_text(L"", SS_PATHELLIPSIS | SS_CENTERIMAGE, ID_PATH, (Box){ 46, 120, 376, 28 }, FONT_TEXT);
    add(L"BUTTON", L"Browse...", WS_TABSTOP | WS_GROUP, ID_BROWSE, (Box){ 440, 118, 84, 32 }, FONT_TEXT);
    add_text(L"", 0, ID_STATUS, (Box){ 56, 158, 468, 20 }, FONT_TEXT);
    add_text(L"", 0, ID_DETAIL, (Box){ 56, 176, 468, 34 }, FONT_SMALL);

    for (size_t i = 0; i < ARRAYSIZE(SEGMENTS); i++) {
        const Segments *g = &SEGMENTS[i];
        const int n = setting_values(g->setting), w = (g->box.w - 4) / n;
        add_text(g->label, SS_CENTERIMAGE, ID_LABEL, (Box){ g->label_x, g->box.y, 92, g->box.h }, FONT_TEXT);
        for (int k = 0; k < n; k++) {
            const int v = g->order[k] - '0';                 /* the best value first */
            wchar_t text[16];
            swprintf(text, ARRAYSIZE(text), L"%hs", setting_info(g->setting)->value[v]);
            add(L"BUTTON", text, BS_AUTORADIOBUTTON | BS_PUSHLIKE | (k ? 0 : WS_GROUP | WS_TABSTOP), option_id(g->setting, v),
                (Box){ g->box.x + 2 + k * w, g->box.y + 2, w, g->box.h - 4 }, FONT_TEXT);
        }
    }
    add(L"BUTTON", L"Fullscreen", BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, option_id(SETTING_FULLSCREEN, 0), FULLSCREEN, FONT_TEXT);
    add_text(L"All other options are in-game, in OPTIONS \u2192 GRAPHICS SET-UP.", 0, ID_NOTE, (Box){ 36, 351, 488, 17 }, FONT_SMALL);

    add(L"BUTTON", L"Open Folder", WS_TABSTOP | WS_GROUP, ID_FOLDER, (Box){ 20, 388, 124, 40 }, FONT_TEXT);
    add(L"BUTTON", L"PLAY", WS_TABSTOP | WS_GROUP | WS_DISABLED, ID_PLAY, (Box){ 380, 388, 160, 40 }, FONT_PLAY);
}

static void apply_dpi(UINT dpi) {
    theme_set_dpi(dpi);
    if (g_icon) DestroyIcon(g_icon);
    g_icon = NULL;
    LoadIconWithScaleDown(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), theme_px(ICON.w), theme_px(ICON.h), &g_icon);
    for (int i = 0; i < g_controls; i++) {
        const RECT r = scaled(g_control[i].box);
        SendMessageW(g_control[i].window, WM_SETFONT, (WPARAM)theme_font(g_control[i].font), FALSE);
        MoveWindow(g_control[i].window, r.left, r.top, r.right - r.left, r.bottom - r.top, FALSE);
    }
    InvalidateRect(g_window, NULL, TRUE);
}

static void paint(HDC dc) {
    RECT r;
    GetClientRect(g_window, &r);
    SetDCBrushColor(dc, COLOR_BACK);
    FillRect(dc, &r, GetStockObject(DC_BRUSH));
    if (g_icon) DrawIconEx(dc, theme_px(ICON.x), theme_px(ICON.y), g_icon, theme_px(ICON.w), theme_px(ICON.h), 0, NULL, DI_NORMAL);
    for (size_t i = 0; i < ARRAYSIZE(CARD); i++) {
        r = scaled(CARD[i]);
        theme_fill_round(dc, &r, 10, COLOR_CARD, COLOR_BORDER);
    }
    r = scaled(FIELD);
    theme_fill_round(dc, &r, 6, COLOR_FIELD, COLOR_BORDER);
    for (size_t i = 0; i < ARRAYSIZE(SEGMENTS); i++) {
        r = scaled(SEGMENTS[i].box);
        theme_fill_round(dc, &r, 6, COLOR_FIELD, COLOR_BORDER);
    }
    r = scaled(DOT);
    theme_dot(dc, &r, status_color());
    if (g_result.state == DISC_CHECKING) {
        r = scaled(PROGRESS);
        SetDCBrushColor(dc, COLOR_FIELD);
        FillRect(dc, &r, GetStockObject(DC_BRUSH));
        r.right = r.left + MulDiv(r.right - r.left, g_progress, 1000);
        SetDCBrushColor(dc, COLOR_ACCENT);
        FillRect(dc, &r, GetStockObject(DC_BRUSH));
    }
}

static void on_paint(void) {
    PAINTSTRUCT ps;
    RECT r;
    HDC screen = BeginPaint(g_window, &ps);
    GetClientRect(g_window, &r);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    paint(dc);
    BitBlt(screen, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    EndPaint(g_window, &ps);
}

static LRESULT text_colors(HDC dc, int id) {
    const bool on_back = id == ID_TITLE || id == ID_SUBTITLE;
    COLORREF text = COLOR_TEXT, back = on_back ? COLOR_BACK : id == ID_PATH ? COLOR_FIELD : COLOR_CARD;
    if (id == ID_SUBTITLE || id == ID_NOTE || id == ID_LABEL) text = COLOR_MUTED;
    if (id == ID_PATH && !g_disc[0]) text = COLOR_MUTED;
    if (id == ID_STATUS) text = status_color();
    if (id == ID_DETAIL) text = g_result.state == DISC_WRONG ? COLOR_ERROR : COLOR_MUTED;
    SetTextColor(dc, text);
    SetBkColor(dc, back);
    SetDCBrushColor(dc, back);
    return (LRESULT)GetStockObject(DC_BRUSH);
}

static LRESULT draw_button(const NMCUSTOMDRAW *draw) {
    const int id = (int)draw->hdr.idFrom;
    if (id == ID_PLAY) return theme_draw_button(draw, LOOK_PLAY, COLOR_BACK);
    if (id == ID_FOLDER) return theme_draw_button(draw, LOOK_BUTTON, COLOR_BACK);
    if (id == ID_BROWSE) return theme_draw_button(draw, LOOK_BUTTON, COLOR_CARD);
    if (id == option_id(SETTING_FULLSCREEN, 0)) return theme_draw_button(draw, LOOK_CHECK, COLOR_CARD);
    return theme_draw_button(draw, LOOK_SEGMENT, COLOR_FIELD);
}

static void command(int id) {
    if (id == ID_PLAY) play();
    else if (id == ID_BROWSE) browse();
    else if (id == ID_FOLDER) ShellExecuteW(g_window, L"open", g_folder, NULL, NULL, SW_SHOWNORMAL);
    else if (id >= ID_OPTION) change_setting(id);
}

static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_PAINT:          on_paint(); return 0;
    case WM_ERASEBKGND:     return 1;
    case WM_CTLCOLORSTATIC: return text_colors((HDC)w, GetDlgCtrlID((HWND)l));
    case WM_NOTIFY:
        if (((const NMHDR *)l)->code == NM_CUSTOMDRAW) return draw_button((const NMCUSTOMDRAW *)l);
        break;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED) command(LOWORD(w));
        return 0;
    case WM_DROPFILES:      dropped((HDROP)w); return 0;
    case WM_DISC_PROGRESS:
        if (w == g_check) {
            const RECT r = scaled(PROGRESS);
            g_progress = (int)l;
            InvalidateRect(window, &r, FALSE);
        }
        return 0;
    case WM_DISC_DONE:
        if (w == g_check) disc_done((DiscResult *)l);
        else free((void *)l);
        return 0;
    case WM_GAME_EXIT:      game_exit((DWORD)w); return 0;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)l;
        SetWindowPos(window, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        apply_dpi(HIWORD(w));
        return 0;
    }
    case WM_DESTROY:        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR arguments, int show) {
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    wchar_t ini[MAX_PATH + 32];
    GetModuleFileNameW(NULL, g_folder, ARRAYSIZE(g_folder));
    wchar_t *slash = wcsrchr(g_folder, L'\\');
    if (slash) *slash = L'\0';
    in_data(ini, ARRAYSIZE(ini), L"launcher.ini");
    disc_cache_open(ini);
    theme_start();

    const WNDCLASSEXW wc = {
        .cbSize = sizeof(wc), .lpfnWndProc = window_proc, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), .lpszClassName = L"ChocoboRacingLauncher",
        .hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1)),
        .hIconSm = LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0)
    };
    RegisterClassExW(&wc);
    g_window = CreateWindowExW(0, wc.lpszClassName, L"Chocobo Racing Launcher", style, CW_USEDEFAULT, CW_USEDEFAULT,
                               CLIENT_W, CLIENT_H, NULL, NULL, instance, NULL);
    if (!g_window) return 1;
    theme_window(g_window);
    create_controls();
    apply_dpi(GetDpiForWindow(g_window));

    /* The right size is known now that the monitor is; in the middle of it. */
    MONITORINFO monitor = { .cbSize = sizeof(monitor) };
    GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &monitor);
    RECT r = { 0, 0, theme_px(CLIENT_W), theme_px(CLIENT_H) };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, GetDpiForWindow(g_window));
    const int width = r.right - r.left, height = r.bottom - r.top;
    SetWindowPos(g_window, NULL, (monitor.rcWork.left + monitor.rcWork.right - width) / 2,
                 (monitor.rcWork.top + monitor.rcWork.bottom - height) / 2, width, height, SWP_NOZORDER);

    show_settings();
    DragAcceptFiles(g_window, TRUE);
    wchar_t last[ARRAYSIZE(g_disc)];
    disc_cache_path(last, ARRAYSIZE(last));
    if (last[0]) set_disc(last);
    else show_disc();
    ShowWindow(g_window, show);
    SetFocus(GetDlgItem(g_window, g_result.state == DISC_OK ? ID_PLAY : ID_BROWSE));

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(g_window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    theme_stop();
    return 0;
}
