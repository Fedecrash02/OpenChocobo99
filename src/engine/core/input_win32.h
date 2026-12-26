#pragma once

#include <windows.h>

// Keyboard and pads. The window procedure forwards every message here; pads that send no
// messages are read by input_poll(), once per VBlank
void input_attach(HWND hwnd);
void input_message(UINT msg, WPARAM wParam, LPARAM lParam);
void input_poll(bool focused);
