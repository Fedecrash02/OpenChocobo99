#include "ps1_speed_unit.h"
#include "ps1_hw.h"
#include <string.h>

/* Where the HUD has "mph": 24 x 16 pixels of 4 bits. */
enum { X = 328, Y = 490, W = 24, H = 16, WORDS = W / 4 };

static bool g_kmh = false;
void ps1_speed_unit_enable(bool kmh) { g_kmh = kmh; }

/* Drawn for the port, as tall as the digits, with the colours of "mph": brighter at the top, a
 * shadow on the right. */
static void draw_kmh(uint16_t pixels[H][WORDS]) {
    static const char *const ROWS[] = {
        "x...............x.x...",
        "x...............x.x...",
        "x...............x.x...",
        "x...x.x........x..x.x.",
        "x..x..xxx.xx...x..xx.x",
        "x.x...x..x..x..x..x..x",
        "xx....x..x..x..x..x..x",
        "x.x...x..x..x.x...x..x",
        "x..x..x..x..x.x...x..x",
        "x...x.x..x..x.x...x..x",
        "x...x.x..x..x.x...x..x"
    };
    static const uint8_t LIGHT[] = { 15, 15, 15, 14, 14, 13, 12, 11, 10, 9, 8 },
                         SHADOW[] = { 4, 4, 3, 3, 3, 3, 2, 2, 1, 1, 1 };
    memset(pixels, 0, H * sizeof(pixels[0]));
    for (int row = 0; row < 11; row++)
        for (int x = 0; ROWS[row][x]; x++) {
            if (ROWS[row][x] != 'x') continue;
            const int next = x + 1;
            pixels[row][x / 4] |= (uint16_t)(LIGHT[row] << x % 4 * 4);
            if (ROWS[row][next] != 'x') pixels[row][next / 4] |= (uint16_t)(SHADOW[row] << next % 4 * 4);
        }
}

static void send(uint16_t pixels[H][WORDS]) {
    ps1_gpu_gp0_write(0xA0000000u);
    ps1_gpu_gp0_write((uint32_t)Y << 16 | X);
    ps1_gpu_gp0_write((uint32_t)H << 16 | WORDS);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < WORDS; x += 2) ps1_gpu_gp0_write((uint32_t)pixels[y][x + 1] << 16 | pixels[y][x]);
}

/* Each race loads "mph" again, and the option can change in the pause. */
uint32_t ps1_speed_unit_shown(uint32_t times_five, uint32_t mph) {
    static uint16_t kmh[H][WORDS], original[H][WORDS];
    static bool replaced = false;
    if (!g_kmh && !replaced) return mph;
    uint16_t now[H][WORDS];
    const uint16_t *vram = ps1_gpu_vram();
    for (int y = 0; y < H; y++) memcpy(now[y], &vram[(Y + y) * 1024 + X], sizeof(now[y]));
    draw_kmh(kmh);
    const bool ours = memcmp(now, kmh, sizeof(now)) == 0;
    if (g_kmh && !ours) {
        memcpy(original, now, sizeof(original));
        send(kmh);
    } else if (!g_kmh && ours) send(original);
    replaced = g_kmh;
    return g_kmh ? times_five / 5u : mph;
}
