#include "platform.h"
#include <windows.h>
#include <mmsystem.h>
#include "input_win32.h"
#include "../gpu/frame_pacer.h"
#include <stdio.h>

static HWND g_hwnd = NULL;
static HINSTANCE g_hinstance = NULL;
static bool g_window_running = false;
static bool g_fullscreen = false;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    input_message(msg, wParam, lParam);
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            g_window_running = false;
            PostQuitMessage(0);
            return 0;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                // Window resized - handled by gpu_resize in main loop
            }
            return 0;
        case WM_SETCURSOR:
            if (g_fullscreen && LOWORD(lParam) == HTCLIENT) {
                SetCursor(NULL);
                return TRUE;
            }
            break;
        case WM_DISPLAYCHANGE:
            frame_pacer_display_changed();
            break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                g_window_running = false;
                PostQuitMessage(0);
            }
            return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

bool platform_create_window(const char* title, u32 width, u32 height, bool fullscreen) {
    g_hinstance = GetModuleHandle(NULL);

    WNDCLASSEX wc = {0};
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hinstance;
    wc.lpszClassName = "ChocoboRacingWindowClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(g_hinstance, MAKEINTRESOURCE(1));       // res/game.rc
    wc.hIconSm = (HICON)LoadImage(g_hinstance, MAKEINTRESOURCE(1), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    if (!RegisterClassEx(&wc)) {
        CR_LOG(CR_LOG_ERROR, "Failed to register window class");
        return false;
    }

    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    RECT rect = {0, 0, (LONG)width, (LONG)height};
    AdjustWindowRect(&rect, style, FALSE);

    g_hwnd = CreateWindowEx(
        0,
        "ChocoboRacingWindowClass",
        title,
        style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left,
        rect.bottom - rect.top,
        NULL, NULL, g_hinstance, NULL
    );

    if (!g_hwnd) {
        CR_LOG(CR_LOG_ERROR, "Failed to create window");
        return false;
    }

    timeBeginPeriod(1);     // short sleeps must be short: frame pacing and audio rely on it
    input_attach(g_hwnd);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    g_window_running = true;
    platform_set_fullscreen(fullscreen);
    return true;
}

void platform_set_fullscreen(bool on) {
    static WINDOWPLACEMENT windowed = { .length = sizeof(WINDOWPLACEMENT) };
    if (!g_hwnd || on == g_fullscreen) return;
    const LONG style = GetWindowLongA(g_hwnd, GWL_STYLE);
    if (on) {
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        if (!GetWindowPlacement(g_hwnd, &windowed) || !GetMonitorInfo(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
        const RECT r = mi.rcMonitor;
        g_fullscreen = true;
        SetWindowLongA(g_hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(g_hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        g_fullscreen = false;
        SetWindowLongA(g_hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_hwnd, &windowed);
        SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

bool platform_pump_events(void) {
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    input_poll(GetForegroundWindow() == g_hwnd);
    return g_window_running;
}

void platform_swap_buffers(void) {
    // Handled by gpu_present
}

void platform_destroy_window(void) {
    if (g_hwnd) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
    g_window_running = false;
}

bool platform_window_running(void) {
    return g_window_running;
}

void* platform_get_window_handle(void) {
    return g_hwnd;
}

u64 platform_get_ticks(void) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (u64)counter.QuadPart;
}

u64 platform_get_freq(void) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return (u64)freq.QuadPart;
}

void platform_sleep_ms(u32 ms) {
    Sleep(ms);
}

void platform_busy_wait_us(u32 us) {
    LARGE_INTEGER freq, start, current;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    u64 target = start.QuadPart + (freq.QuadPart * us) / 1000000;
    do {
        QueryPerformanceCounter(&current);
    } while (current.QuadPart < target);
}