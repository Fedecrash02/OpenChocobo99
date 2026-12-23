#include "platform.h"
#include "input_win32.h"
#include "../pad/sony_hid.h"
#include <stdio.h>
#include <string.h>

// Keyboard -> pad of port 1. Several keys may drive the same button.
static const struct { u8 vk; u16 button; } k_keymap[] = {
    { VK_UP, PLATFORM_PAD_UP },     { VK_DOWN, PLATFORM_PAD_DOWN },
    { VK_LEFT, PLATFORM_PAD_LEFT }, { VK_RIGHT, PLATFORM_PAD_RIGHT },
    { 'Z', PLATFORM_PAD_CROSS },    { VK_SPACE, PLATFORM_PAD_CROSS },
    { 'X', PLATFORM_PAD_CIRCLE },   { 'A', PLATFORM_PAD_SQUARE },
    { 'S', PLATFORM_PAD_TRIANGLE },
    { 'Q', PLATFORM_PAD_L1 },       { 'E', PLATFORM_PAD_R1 },
    { '1', PLATFORM_PAD_L2 },       { '2', PLATFORM_PAD_R2 },
    { VK_RETURN, PLATFORM_PAD_START }, { VK_BACK, PLATFORM_PAD_SELECT },
};
#define KEYMAP_SIZE (sizeof(k_keymap) / sizeof(k_keymap[0]))
#define PORTS 2

static bool g_key_down[KEYMAP_SIZE];
static u16 g_tapped[PORTS];             // pressed since the last read

// USB pads take the first free port in the order they are plugged in
static struct { HANDLE device; u16 product, buttons; u8 sticks[4]; } g_usb[PORTS];     // sticks as in the report: left, right
static bool g_use_sticks = false;

static void key_event(WPARAM vk, bool down) {
    for (size_t i = 0; i < KEYMAP_SIZE; i++) {
        if (k_keymap[i].vk != vk) continue;
        if (down && !g_key_down[i]) g_tapped[0] |= k_keymap[i].button;
        g_key_down[i] = down;
    }
}

static void device_arrived(HANDLE device) {
    RID_DEVICE_INFO info = { .cbSize = sizeof(info) };
    UINT size = sizeof(info);
    if (GetRawInputDeviceInfoA(device, RIDI_DEVICEINFO, &info, &size) == (UINT)-1) return;
    if (info.dwType != RIM_TYPEHID) return;
    const u16 product = (u16)info.hid.dwProductId;
    if (!sony_hid_is_supported((u16)info.hid.dwVendorId, product)) return;
    for (int p = 0; p < PORTS; p++) if (g_usb[p].device == device) return;
    for (int p = 0; p < PORTS; p++) {
        if (g_usb[p].device) continue;
        g_usb[p].device = device;
        g_usb[p].product = product;
        g_usb[p].buttons = 0;
        memset(g_usb[p].sticks, 0x80, sizeof(g_usb[p].sticks));
        printf("[INPUT] USB pad %04X on port %d\n", product, p + 1);
        return;
    }
}

static void device_removed(HANDLE device) {
    for (int p = 0; p < PORTS; p++) {
        if (g_usb[p].device != device) continue;
        memset(&g_usb[p], 0, sizeof(g_usb[p]));
        g_tapped[p] = 0;                // not for the next pad in this port
        printf("[INPUT] USB pad removed from port %d\n", p + 1);
    }
}

static void raw_input(HRAWINPUT handle) {
    union { RAWINPUT raw; u8 bytes[2048]; } in;
    UINT size = sizeof(in);
    if (GetRawInputData(handle, RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
    if (in.raw.header.dwType != RIM_TYPEHID) return;
    for (int p = 0; p < PORTS; p++) {
        if (!g_usb[p].device || g_usb[p].device != in.raw.header.hDevice) continue;
        const RAWHID* hid = &in.raw.data.hid;
        for (DWORD i = 0; i < hid->dwCount; i++) {
            const u8* report = hid->bRawData + i * hid->dwSizeHid;
            u16 now;
            if (!sony_hid_parse(g_usb[p].product, report, hid->dwSizeHid, &now)) continue;
            memcpy(g_usb[p].sticks, report + 1, sizeof(g_usb[p].sticks));
            g_tapped[p] |= now & (u16)~g_usb[p].buttons;
            g_usb[p].buttons = now;
        }
    }
}

void input_attach(HWND hwnd) {
    // Pads already plugged in are announced too, by WM_INPUT_DEVICE_CHANGE
    const RAWINPUTDEVICE d = { .usUsagePage = 0x01, .usUsage = 0x05, .dwFlags = RIDEV_DEVNOTIFY, .hwndTarget = hwnd };
    if (!RegisterRawInputDevices(&d, 1, sizeof(d)))
        printf("[INPUT] raw input not available (error %lu), keyboard only\n", GetLastError());
}

void input_message(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_KEYDOWN: key_event(wParam, true); break;
        case WM_KEYUP:   key_event(wParam, false); break;
        case WM_INPUT:   raw_input((HRAWINPUT)lParam); break;
        case WM_INPUT_DEVICE_CHANGE:
            if (wParam == GIDC_ARRIVAL) device_arrived((HANDLE)lParam);
            else if (wParam == GIDC_REMOVAL) device_removed((HANDLE)lParam);
            break;
        case WM_KILLFOCUS:
            // Releases go to another window from now on: let everything go
            memset(g_key_down, 0, sizeof(g_key_down));
            memset(g_tapped, 0, sizeof(g_tapped));
            for (int p = 0; p < PORTS; p++) {
                g_usb[p].buttons = 0;
                memset(g_usb[p].sticks, 0x80, sizeof(g_usb[p].sticks));
            }
            break;
    }
}

void platform_pad_use_sticks(bool on) { g_use_sticks = on; }

bool platform_pad_sticks(u32 port, u8 sticks[4]) {
    if (!g_use_sticks || port >= PORTS || !g_usb[port].device) return false;
    const u8* s = g_usb[port].sticks;
    sticks[0] = s[2];
    sticks[1] = s[3];
    sticks[2] = s[0];
    sticks[3] = s[1];
    // The game steers an analog pad with the stick alone. While that is at rest let
    // the D-pad and the keyboard move it.
    u16 b = g_usb[port].buttons;
    for (size_t i = 0; port == 0 && i < KEYMAP_SIZE; i++) if (g_key_down[i]) b |= k_keymap[i].button;
    if (s[0] >= 0x5B && s[0] <= 0xA5) {
        const u16 side = b & (PLATFORM_PAD_LEFT | PLATFORM_PAD_RIGHT);
        if (side == PLATFORM_PAD_LEFT) sticks[2] = 0x00;
        else if (side == PLATFORM_PAD_RIGHT) sticks[2] = 0xFF;
    }
    return true;
}

// Port 1 always exists thanks to the keyboard
bool platform_pad_connected(u32 port) { return port == 0 || (port < PORTS && g_usb[port].device); }

u16 platform_pad_buttons(u32 port) {
    if (port >= PORTS) return 0;
    u16 b = g_tapped[port] | g_usb[port].buttons;
    g_tapped[port] = 0;
    if (port == 0)
        for (size_t i = 0; i < KEYMAP_SIZE; i++) if (g_key_down[i]) b |= k_keymap[i].button;

    // A real D-pad cannot report opposite directions at the same time
    const u16 vertical = PLATFORM_PAD_UP | PLATFORM_PAD_DOWN;
    const u16 horizontal = PLATFORM_PAD_LEFT | PLATFORM_PAD_RIGHT;
    if ((b & vertical) == vertical) b &= (u16)~vertical;
    if ((b & horizontal) == horizontal) b &= (u16)~horizontal;
    return b;
}
