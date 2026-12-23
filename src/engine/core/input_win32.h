#pragma once

#include <windows.h>

// Keyboard and USB pads. The window procedure forwards every message here
void input_attach(HWND hwnd);
void input_message(UINT msg, WPARAM wParam, LPARAM lParam);
