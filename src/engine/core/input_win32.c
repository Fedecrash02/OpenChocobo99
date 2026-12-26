#include "platform.h"
#include "input_win32.h"
#include "../pad/sony_hid.h"
#include <hidsdi.h>
#include <hidpi.h>
#include <stdio.h>
#include <stdlib.h>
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
#define PAD_DIRECTIONS (PLATFORM_PAD_UP | PLATFORM_PAD_DOWN | PLATFORM_PAD_LEFT | PLATFORM_PAD_RIGHT)

static bool g_key_down[KEYMAP_SIZE];
static u16 g_tapped[PORTS];             // pressed since the last read

// A pad takes the first free port: a DualShock 4 or DualSense as soon as it is there, the
// others when one of their buttons is pressed for the first time. Windows also shows as pads
// things that are not, and the copy of a pad that some programs make for other games.
typedef struct {
    enum { PAD_NONE, PAD_SONY, PAD_GENERIC, PAD_XBOX } kind;
    HANDLE device;                      // raw input
    u32 slot;                           // of XInput
    u16 product, buttons;
    u8 sticks[4];                       // left x, y, right x, y
} pad_t;
static pad_t g_pad[PORTS];
static bool g_use_sticks = false;

static bool same_pad(const pad_t* a, const pad_t* b) {
    return a->kind == b->kind && (a->kind == PAD_XBOX ? a->slot == b->slot : a->device == b->device);
}

static int port_of(const pad_t* pad) {
    for (int p = 0; p < PORTS; p++) if (g_pad[p].kind && same_pad(&g_pad[p], pad)) return p;
    return -1;
}

static int plug(const pad_t* pad) {
    static const char* const NAME[] = { "", "PlayStation pad", "USB pad", "Xbox pad" };
    for (int p = 0; p < PORTS; p++) {
        if (g_pad[p].kind) continue;
        g_pad[p] = *pad;
        g_pad[p].buttons = 0;
        printf("[INPUT] %s on port %d\n", NAME[pad->kind], p + 1);
        return p;
    }
    return -1;
}

static void unplug(int p) {
    if (p < 0) return;
    memset(&g_pad[p], 0, sizeof(g_pad[p]));
    g_tapped[p] = 0;                    // not for the next pad in this port
    printf("[INPUT] pad removed from port %d\n", p + 1);
}

static void pad_state(int p, u16 buttons, const u8 sticks[4]) {
    memcpy(g_pad[p].sticks, sticks, sizeof(g_pad[p].sticks));
    g_tapped[p] |= buttons & (u16)~g_pad[p].buttons;
    g_pad[p].buttons = buttons;
}

static void key_event(WPARAM vk, bool down) {
    for (size_t i = 0; i < KEYMAP_SIZE; i++) {
        if (k_keymap[i].vk != vk) continue;
        if (down && !g_key_down[i]) g_tapped[0] |= k_keymap[i].button;
        g_key_down[i] = down;
    }
}

// ------------------------------------------------------- pads without a layout of their own

// Any other pad describes its reports to Windows. Its buttons are taken in the order that
// most follow, that of the PlayStation ones.
static struct {
    HANDLE device;
    PHIDP_PREPARSED_DATA layout;
    struct { USAGE usage; LONG low, high; } axis[8];
    int axes;
} g_generic[8];
#define GENERIC_MOST ((int)(sizeof(g_generic) / sizeof(g_generic[0])))

static void generic_arrived(HANDLE device) {
    char name[512] = "";
    UINT size = sizeof(name) - 1;
    if (GetRawInputDeviceInfoA(device, RIDI_DEVICENAME, name, &size) == (UINT)-1) return;
    if (strstr(name, "IG_") || strstr(name, "ig_")) return;     // XInput has it
    int g = 0;
    while (g < GENERIC_MOST && g_generic[g].device) g++;
    size = 0;
    if (g == GENERIC_MOST || GetRawInputDeviceInfoA(device, RIDI_PREPARSEDDATA, NULL, &size) != 0 || !size) return;
    PHIDP_PREPARSED_DATA layout = malloc(size);
    HIDP_VALUE_CAPS caps[32];
    USHORT count = 32;
    if (!layout) return;
    if (GetRawInputDeviceInfoA(device, RIDI_PREPARSEDDATA, layout, &size) == (UINT)-1) { free(layout); return; }
    if (HidP_GetValueCaps(HidP_Input, caps, &count, layout) != HIDP_STATUS_SUCCESS) count = 0;
    g_generic[g].device = device;
    g_generic[g].layout = layout;
    g_generic[g].axes = 0;
    for (int i = 0; i < count && g_generic[g].axes < 8; i++) {
        const USAGE u = caps[i].IsRange ? caps[i].Range.UsageMin : caps[i].NotRange.Usage;
        if (caps[i].UsagePage != 0x01 || u < 0x30 || u > 0x39) continue;
        const int a = g_generic[g].axes++;
        g_generic[g].axis[a].usage = u;
        g_generic[g].axis[a].low = caps[i].LogicalMin;
        g_generic[g].axis[a].high = caps[i].LogicalMax;
        if (caps[i].LogicalMax <= caps[i].LogicalMin)           // FFFFh, read as -1
            g_generic[g].axis[a].high = caps[i].BitSize < 31 ? (1L << caps[i].BitSize) - 1 : 0x7FFFFFFF;
    }
}

static void generic_removed(HANDLE device) {
    for (int g = 0; g < GENERIC_MOST; g++) {
        if (g_generic[g].device != device) continue;
        free(g_generic[g].layout);
        memset(&g_generic[g], 0, sizeof(g_generic[g]));
    }
}

static bool generic_parse(int g, const u8* report, u32 size, u16* buttons, u8 sticks[4]) {
    static const u16 k_order[10] = { PLATFORM_PAD_SQUARE, PLATFORM_PAD_CROSS, PLATFORM_PAD_CIRCLE, PLATFORM_PAD_TRIANGLE,
        PLATFORM_PAD_L1, PLATFORM_PAD_R1, PLATFORM_PAD_L2, PLATFORM_PAD_R2, PLATFORM_PAD_SELECT, PLATFORM_PAD_START };
    USAGE pressed[64];
    ULONG count = 64;
    if (HidP_GetUsages(HidP_Input, 0x09, 0, pressed, &count, g_generic[g].layout, (PCHAR)report, size) != HIDP_STATUS_SUCCESS) return false;
    u16 out = 0;
    for (ULONG i = 0; i < count; i++) if (pressed[i] >= 1 && pressed[i] <= 10) out |= k_order[pressed[i] - 1];

    u32 hat = 8;
    memset(sticks, 0x80, 4);
    for (int a = 0; a < g_generic[g].axes; a++) {
        const USAGE u = g_generic[g].axis[a].usage;
        const LONG low = g_generic[g].axis[a].low, high = g_generic[g].axis[a].high;
        ULONG raw = 0;
        if (HidP_GetUsageValue(HidP_Input, 0x01, 0, u, &raw, g_generic[g].layout, (PCHAR)report, size) != HIDP_STATUS_SUCCESS) continue;
        LONG v = (LONG)raw;
        if (low < 0 && v > high) v -= high - low + 1;           // the value comes without its sign
        if (v < low || v > high) continue;                      // a hat at rest
        if (u == 0x39) { hat = (u32)(v - low) * (high - low == 3 ? 2u : 1u); continue; }
        const int to = u == 0x30 ? 0 : u == 0x31 ? 1 : u == 0x32 ? 2 : u == 0x35 ? 3 : -1;     // X, Y, Z, Rz
        if (to >= 0) sticks[to] = (u8)((s64)(v - low) * 255 / (high - low));
    }
    out |= pad_hat_buttons(hat);
    if (hat >= 8) out |= pad_stick_buttons(sticks[0], sticks[1]);
    *buttons = out;
    return true;
}

// --------------------------------------------------------------------------- raw input

static void device_arrived(HANDLE device) {
    RID_DEVICE_INFO info = { .cbSize = sizeof(info) };
    UINT size = sizeof(info);
    if (GetRawInputDeviceInfoA(device, RIDI_DEVICEINFO, &info, &size) == (UINT)-1) return;
    if (info.dwType != RIM_TYPEHID) return;
    pad_t pad = { .kind = PAD_SONY, .device = device, .product = (u16)info.hid.dwProductId, .sticks = { 0x80, 0x80, 0x80, 0x80 } };
    if (!sony_hid_is_supported((u16)info.hid.dwVendorId, pad.product)) {
        for (int g = 0; g < GENERIC_MOST; g++) if (g_generic[g].device == device) return;
        printf("[INPUT] controller %04lX:%04lX\n", info.hid.dwVendorId, info.hid.dwProductId);
        generic_arrived(device);
    } else if (port_of(&pad) < 0) plug(&pad);
}

static void device_removed(HANDLE device) {
    const pad_t sony = { .kind = PAD_SONY, .device = device }, generic = { .kind = PAD_GENERIC, .device = device };
    unplug(port_of(&sony));
    unplug(port_of(&generic));
    generic_removed(device);
}

static void raw_input(HRAWINPUT handle) {
    union { RAWINPUT raw; u8 bytes[2048]; } in;
    UINT size = sizeof(in);
    if (GetRawInputData(handle, RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
    if (in.raw.header.dwType != RIM_TYPEHID) return;
    const HANDLE device = in.raw.header.hDevice;
    const pad_t sony = { .kind = PAD_SONY, .device = device };
    pad_t generic = { .kind = PAD_GENERIC, .device = device, .sticks = { 0x80, 0x80, 0x80, 0x80 } };
    int p = port_of(&sony), g = 0;
    while (g < GENERIC_MOST && (!device || g_generic[g].device != device)) g++;
    if (p < 0 && g == GENERIC_MOST) return;
    const RAWHID* hid = &in.raw.data.hid;
    for (DWORD i = 0; i < hid->dwCount; i++) {
        const u8* report = hid->bRawData + i * hid->dwSizeHid;
        u16 now;
        u8 sticks[4];
        if (g == GENERIC_MOST) {
            if (sony_hid_parse(g_pad[p].product, report, hid->dwSizeHid, &now, sticks)) pad_state(p, now, sticks);
        } else if (generic_parse(g, report, hid->dwSizeHid, &now, sticks)) {
            p = port_of(&generic);
            if (p < 0 && (now & ~PAD_DIRECTIONS)) p = plug(&generic);
            if (p >= 0) pad_state(p, now, sticks);
        }
    }
}

// ------------------------------------------------------------------------------ XInput

// Xbox pads, and the many that behave as one. The library is part of Windows, but its name
// depends on the version.
typedef struct { DWORD packet; WORD buttons; BYTE left, right; SHORT lx, ly, rx, ry; } xinput_state_t;
typedef DWORD (WINAPI * xinput_get_t)(DWORD, xinput_state_t*);
static xinput_get_t g_xinput;
static struct { bool there, copy, pressed; } g_xbox[4];
static u32 g_polls;

static void xinput_start(void) {
    static const char* const DLL[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    for (int i = 0; i < 3 && !g_xinput; i++) {
        const HMODULE m = LoadLibraryExA(DLL[i], NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) g_xinput = (xinput_get_t)(void*)GetProcAddress(m, "XInputGetState");
    }
}

static void xinput_parse(const xinput_state_t* s, u16* buttons, u8 sticks[4]) {
    static const struct { WORD from; u16 to; } k_map[] = {
        { 0x0001, PLATFORM_PAD_UP }, { 0x0002, PLATFORM_PAD_DOWN }, { 0x0004, PLATFORM_PAD_LEFT }, { 0x0008, PLATFORM_PAD_RIGHT },
        { 0x0010, PLATFORM_PAD_START }, { 0x0020, PLATFORM_PAD_SELECT }, { 0x0100, PLATFORM_PAD_L1 }, { 0x0200, PLATFORM_PAD_R1 },
        { 0x1000, PLATFORM_PAD_CROSS }, { 0x2000, PLATFORM_PAD_CIRCLE }, { 0x4000, PLATFORM_PAD_SQUARE }, { 0x8000, PLATFORM_PAD_TRIANGLE }
    };
    u16 out = 0;
    for (size_t i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++) if (s->buttons & k_map[i].from) out |= k_map[i].to;
    if (s->left > 64) out |= PLATFORM_PAD_L2;
    if (s->right > 64) out |= PLATFORM_PAD_R2;
    sticks[0] = (u8)((s->lx + 32768) >> 8);
    sticks[1] = (u8)((32767 - s->ly) >> 8);     // up is positive
    sticks[2] = (u8)((s->rx + 32768) >> 8);
    sticks[3] = (u8)((32767 - s->ry) >> 8);
    if (!(out & PAD_DIRECTIONS)) out |= pad_stick_buttons(sticks[0], sticks[1]);
    *buttons = out;
}

// Programs like DS4Windows or Steam show a PlayStation pad as an Xbox one too: it presses
// the same buttons at the same time.
static bool is_copy(u16 buttons) {
    for (int p = 0; p < PORTS; p++)
        if ((g_pad[p].kind == PAD_SONY || g_pad[p].kind == PAD_GENERIC) && (g_pad[p].buttons & buttons & ~PAD_DIRECTIONS)) return true;
    return false;
}

void input_poll(bool focused) {
    if (!g_xinput) return;
    const u32 n = g_polls++;
    for (u32 i = 0; i < 4; i++) {
        // To ask for a pad that is not there takes long: one at a time, twice a second
        if (!g_xbox[i].there && n % 32u != i * 8u) continue;
        const pad_t pad = { .kind = PAD_XBOX, .slot = i, .sticks = { 0x80, 0x80, 0x80, 0x80 } };
        xinput_state_t state;
        memset(&state, 0, sizeof(state));
        int p = port_of(&pad);
        if (g_xinput(i, &state) != ERROR_SUCCESS) {
            if (p >= 0) unplug(p);
            memset(&g_xbox[i], 0, sizeof(g_xbox[i]));
            continue;
        }
        g_xbox[i].there = true;
        if (!focused || g_xbox[i].copy) continue;
        u16 now;
        u8 sticks[4];
        xinput_parse(&state, &now, sticks);
        if (p < 0) {
            const bool before = g_xbox[i].pressed;      // the original may be a moment behind its copy
            g_xbox[i].pressed = now & ~PAD_DIRECTIONS;
            if (!g_xbox[i].pressed) continue;
            if (is_copy(now)) g_xbox[i].copy = true;
            else if (before) p = plug(&pad);
        }
        if (p >= 0) pad_state(p, now, sticks);
    }
}

void input_attach(HWND hwnd) {
    // Pads already plugged in are announced too, by WM_INPUT_DEVICE_CHANGE
    const RAWINPUTDEVICE d[2] = {       // game pads, and joysticks: many pads say they are one
        { .usUsagePage = 0x01, .usUsage = 0x05, .dwFlags = RIDEV_DEVNOTIFY, .hwndTarget = hwnd },
        { .usUsagePage = 0x01, .usUsage = 0x04, .dwFlags = RIDEV_DEVNOTIFY, .hwndTarget = hwnd }
    };
    xinput_start();
    if (!RegisterRawInputDevices(d, 2, sizeof(d[0])))
        printf("[INPUT] raw input not available (error %lu): keyboard and Xbox pads only\n", GetLastError());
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
                g_pad[p].buttons = 0;
                memset(g_pad[p].sticks, 0x80, sizeof(g_pad[p].sticks));
            }
            break;
    }
}

void platform_pad_use_sticks(bool on) { g_use_sticks = on; }

bool platform_pad_sticks(u32 port, u8 sticks[4]) {
    if (!g_use_sticks || port >= PORTS || !g_pad[port].kind) return false;
    const u8* s = g_pad[port].sticks;
    sticks[0] = s[2];
    sticks[1] = s[3];
    sticks[2] = s[0];
    sticks[3] = s[1];
    // The game steers an analog pad with the stick alone. While that is at rest let
    // the D-pad and the keyboard move it.
    u16 b = g_pad[port].buttons;
    for (size_t i = 0; port == 0 && i < KEYMAP_SIZE; i++) if (g_key_down[i]) b |= k_keymap[i].button;
    if (s[0] >= 0x5B && s[0] <= 0xA5) {
        const u16 side = b & (PLATFORM_PAD_LEFT | PLATFORM_PAD_RIGHT);
        if (side == PLATFORM_PAD_LEFT) sticks[2] = 0x00;
        else if (side == PLATFORM_PAD_RIGHT) sticks[2] = 0xFF;
    }
    return true;
}

// Port 1 always exists thanks to the keyboard
bool platform_pad_connected(u32 port) { return port == 0 || (port < PORTS && g_pad[port].kind != PAD_NONE); }

u16 platform_pad_buttons(u32 port) {
    if (port >= PORTS) return 0;
    u16 b = g_tapped[port] | g_pad[port].buttons;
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
