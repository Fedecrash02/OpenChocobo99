/* PS1 GPU front end: VRAM, GP0/GP1 ports, GPUSTAT and display scan-out.
 *
 * GP0 packets are framed with their exact hardware length, so the command
 * stream stays in sync whatever the primitive. Everything is drawn in software
 * into the 1024x512 VRAM, which is the only storage: texture pages, CLUTs,
 * read-back, render-to-texture and double buffering need no special cases.
 *
 * With --widescreen the primitives of races, menus and story are then drawn once more on a
 * separate surface, wider than the frame buffers. With --60fps the images between
 * two steps have a surface of their own too. When a graphics option needs the
 * hardware renderer (engine/gpu/hires.h) these surfaces are there, and what goes to
 * the frame buffers is always drawn once more. VRAM never depends on them. */
#include "ps1_game.h"
#include "ps1_hw.h"
#include "ps1_runtime.h"
#include "ps1_widescreen.h"
#include "ps1_menu60.h"
#include "ps1_subpixel.h"
#include "engine/gpu/hires.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* gpu.c: draws an RGBA image of that aspect ratio in the window and swaps buffers. */
extern void gpu_present_image(const uint32_t *rgba, uint32_t w, uint32_t h, double aspect, double fps);
extern void frame_pacer_new_image(void);
extern bool frame_pacer_due(void);

#define VRAM_W 1024u
#define VRAM_H 512u

#define VRAM_BANKS 2u

static uint16_t vram[VRAM_W * VRAM_H * VRAM_BANKS];
static uint32_t last_row = VRAM_H - 1u;                 /* a mask */

typedef enum { GP0_COMMAND, GP0_PARAMS, GP0_POLYLINE, GP0_IMAGE_IN } gp0_state_t;

static struct {
    gp0_state_t state;
    uint32_t packet[16];
    uint32_t have, need;

    struct { uint32_t x, y, w, h, cx, cy; } in, out;    /* CPU->VRAM, VRAM->CPU */
    bool     out_active;
    uint32_t read_latch;

    uint32_t draw_mode, tex_window, area_tl, area_br, offset, mask_bits;

    bool     irq, disabled;
    uint32_t dma_dir, disp_start, h_range, v_range, mode;
    uint32_t field;
    uint32_t line_color, line_from;                     /* polyline in progress */
    uint32_t primitives;
    uint32_t uploads;
} g;

const uint16_t *ps1_gpu_vram(void) { return vram; }
void ps1_gpu_second_bank(bool on) { last_row = (on ? VRAM_BANKS : 1u) * VRAM_H - 1u; }
bool ps1_gpu_is_pal(void) { return (g.mode >> 3) & 1; }

/* Where primitives are drawn: VRAM or one of the two other surfaces. Coordinates
 * are always those of VRAM; the other surfaces have a margin on both sides of the
 * frame buffer, so their x starts at -margin. */
typedef struct {
    uint16_t *origin;
    uint32_t  pitch;
    int32_t   margin;
    bool      menu;                                     /* wide menu: see draw_menu_quad() */
    bool      to_bottom;                                /* scene that also fills the rows of PS1_WIDE_BOTTOM */
    int32_t   x1, x2, y2;                               /* clip limits */
    bool      hires;                                    /* on a surface of the hardware renderer */
    bool      unseen;                                   /* see nobody_looks() */
} target_t;
static target_t target = { .origin = vram, .pitch = VRAM_W };

static uint16_t wide[PS1_WIDE_W * VRAM_H];              /* --widescreen */
static uint8_t  wide_row[VRAM_H];                       /* rows drawn as part of a wider picture */

/* --60fps: one image is on display, or about to be, while the next is drawn. */
static struct { uint16_t px[PS1_WIDE_W * VRAM_H]; uint32_t y; bool is_wide; } extra[2];
static uint32_t extra_next;                             /* the one to draw */
static bool     extra_drawing, extra_done, extra_ready; /* ready: extra[!extra_next] goes with the frame on display */
static uint32_t vblanks_shown;

/* What is drawn on the frame buffers, the first 320 columns, goes to another surface as
 * well. The drawing area can be a part of them: the book of the story moves its sides. */
static bool copy_enabled(void) {
    const uint32_t x1 = g.area_tl & 0x3FF, x2 = g.area_br & 0x3FF;
    return (ps1_wide_margin || hires_enabled()) && !extra_drawing && x1 < x2 && x2 < 320 &&
           (hires_enabled() || ps1_widescreen_view() != PS1_VIEW_PLAIN);
}

/* During a race the hardware renderer shows its own surface, and the game never looks at the
 * frame buffers: to fill their triangles in VRAM too would be a quarter of the whole work.
 * If something did look, they would be drawn from then on. */
static bool looked_at, left_out;
static bool nobody_looks(void) {
    const bool yes = !looked_at && hires_enabled() && ps1_game_state() == GAME_STATE_RACE;
    left_out |= yes;
    return yes;
}
static void look_at(uint32_t x, uint32_t y) { looked_at |= left_out && x < 320 && y < VRAM_H; }

static inline uint16_t *px(uint32_t x, uint32_t y) {
    return &vram[(y & last_row) * VRAM_W + (x & (VRAM_W - 1))];
}

static inline void put_masked(uint32_t x, uint32_t y, uint16_t v) {
    uint16_t *p = px(x, y);
    if ((g.mask_bits & 2) && (*p & 0x8000)) return;
    *p = v | ((g.mask_bits & 1) ? 0x8000 : 0);
}

static inline uint32_t rgb15(uint16_t c) {
    uint32_t r = c & 31, gr = (c >> 5) & 31, b = (c >> 10) & 31;
    r = (r << 3) | (r >> 2); gr = (gr << 3) | (gr >> 2); b = (b << 3) | (b >> 2);
    return r | gr << 8 | b << 16 | 0xFF000000u;
}

/* ---------------------------------------------------------- rasteriser -- */

typedef struct {
    int32_t x, y, r, g, b, u, v;
    float   dx, dy, depth;                      /* what is lost in x and y, and the depth, if known (hardware renderer) */
} vertex_t;

typedef struct {
    bool     textured, raw, semi, shaded, dither;
    uint32_t page_x, page_y, depth;             /* depth: 0=4bpp 1=8bpp 2=15bpp */
    uint32_t clut_x, clut_y;
    uint32_t blend;
    int32_t  u1, v1, u2, v2;                    /* texels of the primitive (hardware renderer) */
    bool     flat;                              /* 2D at its own size, or a sprite (same) */
} paint_t;

static inline int32_t sext11(uint32_t v) { return (int32_t)((v & 0x7FF) ^ 0x400) - 0x400; }

static vertex_t make_vertex(uint32_t pos, uint32_t color) {
    vertex_t v = { 0 };
    v.x = sext11(pos) + sext11(g.offset);
    v.y = sext11(pos >> 16) + sext11(g.offset >> 11);
    v.r = (int32_t)(color & 0xFF);
    v.g = (int32_t)((color >> 8) & 0xFF);
    v.b = (int32_t)((color >> 16) & 0xFF);
    return v;
}

/* The exact coordinates that came with word i of the packet, if any. */
static bool     packet_sprite;                          /* the packet being received is one */
static ps1_precise_t packet_precise[16];
static uint16_t      packet_known;              /* bit i: packet_precise[i] is valid */

static void add_precision(vertex_t *v, uint32_t i) {
    if (!(packet_known >> i & 1)) return;
    const float dx = packet_precise[i].x - (float)sext11(g.packet[i]), dy = packet_precise[i].y - (float)sext11(g.packet[i] >> 16);
    if (packet_sprite) {                                /* flat: it has no perspective */
        if (fabsf(dx) <= PS1_SPRITE_ROUNDING && fabsf(dy) <= PS1_SPRITE_ROUNDING) { v->dx = dx; v->dy = dy; }
        return;
    }
    if (dx <= -1.5f || dx >= 1.5f || dy <= -1.5f || dy >= 1.5f) return;     /* clamped by the GTE */
    v->dx = dx;
    v->dy = dy;
    v->depth = packet_precise[i].z;
}

static inline int32_t clip_x1(void) { return target.x1; }
static inline int32_t clip_y1(void) { return (int32_t)((g.area_tl >> 10) & 0x1FF); }
static inline int32_t clip_x2(void) { return target.x2; }
static inline int32_t clip_y2(void) { return target.y2; }

/* In 480-line interlaced mode the lines being displayed are skipped, unless
 * E1h bit 10 allows drawing to the display area. */
static inline bool line_skipped(int32_t y) {
    if ((g.mode & 0x24) != 0x24 || (g.draw_mode & 0x400)) return false;
    return (((uint32_t)y ^ (g.disp_start >> 10) ^ g.field) & 1) == 0;
}

static inline uint16_t fetch_texel(const paint_t *p, uint32_t u, uint32_t v) {
    const uint32_t w = g.tex_window;
    const uint32_t mu = (w & 0x1F) << 3, mv = ((w >> 5) & 0x1F) << 3;
    u = ((u & 0xFF) & ~mu) | ((((w >> 10) & 0x1F) << 3) & mu);
    v = ((v & 0xFF) & ~mv) | ((((w >> 15) & 0x1F) << 3) & mv);
    if (p->depth == 0) {
        const uint16_t t = *px(p->page_x + (u >> 2), p->page_y + v);
        return *px(p->clut_x + ((t >> ((u & 3) * 4)) & 0xF), p->clut_y);
    }
    if (p->depth == 1) {
        const uint16_t t = *px(p->page_x + (u >> 1), p->page_y + v);
        return *px(p->clut_x + ((t >> ((u & 1) * 8)) & 0xFF), p->clut_y);
    }
    return *px(p->page_x + u, p->page_y + v);
}

static inline uint32_t blend_channel(uint32_t mode, uint32_t b, uint32_t f) {
    uint32_t v;
    switch (mode) {
    case 0:  return (b + f) >> 1;
    case 1:  v = b + f; break;
    case 2:  return b > f ? b - f : 0;
    default: v = b + (f >> 2); break;
    }
    return v > 31 ? 31 : v;
}

static const int8_t k_dither[4][4] = {
    { -4, 0, -3, 1 }, { 2, -2, 3, -1 }, { -3, 1, -4, 0 }, { 3, -1, 2, -2 }
};

static inline uint32_t to5(int32_t c, int32_t d) {
    c += d;
    return c < 0 ? 0 : (c > 255 ? 31 : (uint32_t)c >> 3);
}

/* Colours are 8 bits per channel; coordinates are already clipped. */
static inline void plot(const paint_t *p, int32_t x, int32_t y, int32_t r, int32_t gr, int32_t b,
                        uint32_t u, uint32_t v) {
    uint16_t *dst = target.origin + (int32_t)((uint32_t)y * target.pitch) + x;
    if ((g.mask_bits & 2) && (*dst & 0x8000)) return;

    const int32_t d = p->dither ? k_dither[y & 3][x & 3] : 0;
    uint32_t fr, fg, fb, stp = 0;
    bool semi = p->semi;
    if (p->textured) {
        const uint16_t t = fetch_texel(p, u, v);
        if (t == 0) return;                             /* fully transparent texel */
        stp = t & 0x8000;
        semi = semi && stp;
        fr = t & 31; fg = (t >> 5) & 31; fb = (t >> 10) & 31;
        if (!p->raw) {                                  /* 128 is neutral */
            fr = to5((int32_t)(fr * (uint32_t)r) >> 4, d);
            fg = to5((int32_t)(fg * (uint32_t)gr) >> 4, d);
            fb = to5((int32_t)(fb * (uint32_t)b) >> 4, d);
        }
    } else {
        fr = to5(r, d); fg = to5(gr, d); fb = to5(b, d);
    }
    if (semi) {
        const uint16_t o = *dst;
        fr = blend_channel(p->blend, o & 31, fr);
        fg = blend_channel(p->blend, (o >> 5) & 31, fg);
        fb = blend_channel(p->blend, (o >> 10) & 31, fb);
    }
    *dst = (uint16_t)(fr | fg << 5 | fb << 10 | stp | ((g.mask_bits & 1) ? 0x8000u : 0u));
}

static inline int64_t floor_div(int64_t a, int64_t b) {         /* b > 0 */
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* First pixel at or right of the edge a->b on scanline y (a.y < b.y). */
static inline int32_t edge_x(const vertex_t *a, const vertex_t *b, int32_t y) {
    const int64_t dy = b->y - a->y;
    return a->x + (int32_t)-floor_div(-(int64_t)(b->x - a->x) * (y - a->y), dy);
}

#define FRAC 12

/* One line of a triangle. The kind of paint is constant along it: draw_span()
 * makes the compiler build one loop for each of the common kinds. */
static inline __attribute__((always_inline)) void span(paint_t p, int32_t x, int32_t x_end, int32_t y, int64_t *at,
                                                       const int64_t *ddx, bool textured, bool raw, bool semi, bool shaded) {
    p.textured = textured;
    p.raw = raw;
    p.semi = semi;
    for (; x < x_end; x++) {
        plot(&p, x, y, (int32_t)(at[0] >> FRAC), (int32_t)(at[1] >> FRAC), (int32_t)(at[2] >> FRAC),
             (uint32_t)(at[3] >> FRAC), (uint32_t)(at[4] >> FRAC));
        if (shaded) { at[0] += ddx[0]; at[1] += ddx[1]; at[2] += ddx[2]; }
        if (textured) { at[3] += ddx[3]; at[4] += ddx[4]; }
    }
}

static void draw_span(const paint_t *p, int32_t x, int32_t x_end, int32_t y, int64_t *at, const int64_t *ddx) {
    if (!p->textured)    span(*p, x, x_end, y, at, ddx, false, false, p->semi, true);
    else if (p->raw)     span(*p, x, x_end, y, at, ddx, true, true, p->semi, false);
    else if (p->semi)    span(*p, x, x_end, y, at, ddx, true, false, true, true);
    else if (p->shaded)  span(*p, x, x_end, y, at, ddx, true, false, false, true);
    else                 span(*p, x, x_end, y, at, ddx, true, false, false, false);
}

/* Oversized polygons are discarded by the hardware. */
static bool too_large(const vertex_t *a, const vertex_t *b, const vertex_t *c) {
    const int32_t x1 = a->x < b->x ? (a->x < c->x ? a->x : c->x) : (b->x < c->x ? b->x : c->x);
    const int32_t x2 = a->x > b->x ? (a->x > c->x ? a->x : c->x) : (b->x > c->x ? b->x : c->x);
    const int32_t y1 = a->y < b->y ? (a->y < c->y ? a->y : c->y) : (b->y < c->y ? b->y : c->y);
    const int32_t y2 = a->y > b->y ? (a->y > c->y ? a->y : c->y) : (b->y > c->y ? b->y : c->y);
    return x2 - x1 >= 1024 || y2 - y1 >= 512;
}

/* Where the sprites of the scene are in the memory of the primitives, a mark per word.
 * The images between two steps reuse the addresses of the step: they have their own. */
enum { PRIMITIVES = 0x80112000, PRIMITIVES_SIZE = 2 * 0x1B000, PRIMITIVE_PTR = 0x8007AF94, BUILD_INDEX = 0x8007AF8C };
static uint8_t  sprite_words[2][PRIMITIVES_SIZE / 4];
static uint8_t *sprite_set = sprite_words[0];
static uint32_t sprite_start;

void ps1_gpu_sprites_clear(bool between) {
    sprite_set = sprite_words[between];
    if (!hires_enabled()) return;
    const uint32_t half = PRIMITIVES_SIZE / 8, buffer = ps1_mem_read32(NULL, BUILD_INDEX) & 1u;
    memset(sprite_set + buffer * half, 0, half);
}
void ps1_gpu_sprites_main(void) { sprite_set = sprite_words[0]; }

void ps1_gpu_sprite_begin(void) { sprite_start = ps1_mem_read32(NULL, PRIMITIVE_PTR) - PRIMITIVES; }
void ps1_gpu_sprite_end(void) {
    const uint32_t end = ps1_mem_read32(NULL, PRIMITIVE_PTR) - PRIMITIVES;
    if (hires_enabled() && sprite_start < end && end <= PRIMITIVES_SIZE) memset(sprite_set + sprite_start / 4u, 1, (end - sprite_start) / 4u);
    ps1_subpixel_sprite_done();
}
static bool is_sprite(uint32_t addr) {
    const uint32_t at = (addr | 0x80000000u) - PRIMITIVES;
    return at < PRIMITIVES_SIZE && sprite_set[at / 4u];
}

static HiresPaint hires_paint(const paint_t *p) {
    return (HiresPaint){ p->textured, p->raw, p->semi, p->dither, false, p->flat, p->page_x, p->page_y, p->depth, p->clut_x, p->clut_y,
                         p->blend, g.tex_window, p->u1, p->v1, p->u2, p->v2 };
}

/* The objects of a scene are projected one by one: the same edge of two of them can end
 * up some hundredths of a pixel apart, which whole coordinates hid and precise ones
 * show as a crack. So the solid polygons of a scene are drawn larger by GROW pixels on
 * each side, with their textures and perspective continued. n corners, in order. */
#define GROW 0.3f
static void grow(HiresVertex *const c[], int n) {
    float nx[4], ny[4], area = 0.0f;
    for (int i = 0; i < n; i++) {                       /* normal of the side from i to the next */
        const HiresVertex *a = c[i], *b = c[(i + 1) % n];
        const float x = b->x - a->x, y = b->y - a->y, length = sqrtf(x * x + y * y);
        if (length < 0.05f) return;
        nx[i] = y / length;
        ny[i] = -x / length;
        area += a->x * b->y - b->x * a->y;
    }
    const float out = area > 0.0f ? GROW : -GROW;
    HiresVertex grown[4];
    for (int i = 0; i < n; i++) {
        const int before = (i + n - 1) % n;
        const HiresVertex *v = c[i], *a = c[before], *b = c[(i + 1) % n];
        const float together = 1.0f + nx[i] * nx[before] + ny[i] * ny[before], k = out / (together > 0.5f ? together : 0.5f);
        const float dx = (nx[i] + nx[before]) * k, dy = (ny[i] + ny[before]) * k;
        grown[i] = *v;
        grown[i].x += dx;
        grown[i].y += dy;
        /* u / depth, v / depth and 1 / depth are planes on the screen: through v and its neighbours */
        const float ax = a->x - v->x, ay = a->y - v->y, bx = b->x - v->x, by = b->y - v->y, det = ax * by - bx * ay;
        if (det > -0.5f && det < 0.5f) continue;
        const float s = (dx * by - bx * dy) / det, t = (ax * dy - dx * ay) / det, r = 1.0f - s - t;
        const float q = r / v->depth + s / a->depth + t / b->depth;
        if (q * v->depth < 0.5f || q * v->depth > 2.0f) continue;
        grown[i].depth = 1.0f / q;
        grown[i].u = (r * v->u / v->depth + s * a->u / a->depth + t * b->u / b->depth) / q;
        grown[i].v = (r * v->v / v->depth + s * a->v / a->depth + t * b->v / b->depth) / q;
    }
    for (int i = 0; i < n; i++) *c[i] = grown[i];
}

/* Three or four vertices; the hardware discards the triangles that are too large. */
static void draw_hires(const paint_t *p, const vertex_t *v, int n) {
    const HiresPaint paint = hires_paint(p);
    HiresVertex h[4];
    bool scene = !p->semi;
    for (int i = 0; i < n; i++) {
        h[i] = (HiresVertex){ (float)v[i].x + v[i].dx, (float)v[i].y + v[i].dy, v[i].depth, (float)v[i].u, (float)v[i].v,
                              (uint8_t)v[i].r, (uint8_t)v[i].g, (uint8_t)v[i].b };
        scene &= v[i].depth > 0.0f;
    }
    /* A page inside the frame buffers: VRAM changed there without notice. */
    if (p->textured) look_at(p->page_x, p->page_y);
    if (p->textured && p->page_x < 320 && p->page_y < VRAM_H) hires_vram_changed(vram, (int32_t)p->page_x, (int32_t)p->page_y, 256, 256);
    if (scene) grow(n == 4 ? (HiresVertex *[]){ &h[0], &h[1], &h[3], &h[2] } : (HiresVertex *[]){ &h[0], &h[1], &h[2] }, n);
    if (!too_large(&v[0], &v[1], &v[2])) hires_triangle(&paint, &h[0]);
    if (n == 4 && !too_large(&v[1], &v[2], &v[3])) hires_triangle(&paint, &h[1]);
}

/* Top-left fill rule: a pixel is covered when left <= x < right, top <= y <
 * bottom, so shared edges are drawn exactly once. */
static void draw_triangle(const paint_t *p, const vertex_t *v0, const vertex_t *v1, const vertex_t *v2) {
    const vertex_t *s[3] = { v0, v1, v2 };
    #define SWAP(i, j) do { const vertex_t *t_ = s[i]; s[i] = s[j]; s[j] = t_; } while (0)
    if (s[1]->y < s[0]->y) SWAP(0, 1);
    if (s[2]->y < s[0]->y) SWAP(0, 2);
    if (s[2]->y < s[1]->y) SWAP(1, 2);
    #undef SWAP
    const vertex_t *a = s[0], *b = s[1], *c = s[2];

    if (target.unseen || too_large(a, b, c)) return;
    const int64_t area = (int64_t)(b->x - a->x) * (c->y - a->y) - (int64_t)(c->x - a->x) * (b->y - a->y);
    if (area == 0) return;
    const bool long_edge_left = area > 0;

    /* Attribute planes, anchored at the leftmost vertex. */
    const vertex_t *o = v0;
    if (v1->x <= o->x) o = v1;
    if (v2->x <= o->x) o = v2;
    int64_t base[5], ddx[5], ddy[5];
    const int32_t *va = &a->r, *vb = &b->r, *vc = &c->r, *vo = &o->r;
    for (int i = 0; i < 5; i++) {
        const int64_t ab = vb[i] - va[i], ac = vc[i] - va[i];
        ddx[i] = (ab * (c->y - a->y) - ac * (b->y - a->y)) * (1 << FRAC) / area;
        ddy[i] = (ac * (b->x - a->x) - ab * (c->x - a->x)) * (1 << FRAC) / area;
        base[i] = ((int64_t)vo[i] << FRAC) + (1 << (FRAC - 1));
    }

    int32_t y = a->y > clip_y1() ? a->y : clip_y1();
    const int32_t y_end = c->y <= clip_y2() ? c->y : clip_y2() + 1;
    for (; y < y_end; y++) {
        if (line_skipped(y)) continue;
        const int32_t xl = edge_x(a, c, y);
        const int32_t xs = y < b->y ? edge_x(a, b, y) : edge_x(b, c, y);
        int32_t x = long_edge_left ? xl : xs, x_end = long_edge_left ? xs : xl;
        if (x < clip_x1()) x = clip_x1();
        if (x_end > clip_x2() + 1) x_end = clip_x2() + 1;
        if (x >= x_end) continue;
        int64_t at[5];
        for (int i = 0; i < 5; i++) at[i] = base[i] + ddx[i] * (x - o->x) + ddy[i] * (y - o->y);
        draw_span(p, x, x_end, y, at, ddx);
    }
}

static void set_page(paint_t *p, uint32_t page) {
    p->page_x = (page & 0xF) * 64;
    p->page_y = (((page >> 4) & 1) * 256 + (page & PS1_SECOND_BANK_MODE ? VRAM_H : 0)) & last_row;
    p->blend = (page >> 5) & 3;
    p->depth = (page >> 7) & 3;
}

static void set_clut(paint_t *p, uint32_t clut) {
    p->clut_x = (clut & 0x3F) * 16;
    p->clut_y = (clut >> 6) & last_row;
}

static void draw_quad(const paint_t *p, const vertex_t v[4]) {
    if (target.hires) { draw_hires(p, v, 4); return; }
    draw_triangle(p, &v[0], &v[1], &v[2]);
    draw_triangle(p, &v[1], &v[2], &v[3]);
}

static void clip_columns(int32_t x1, int32_t x2) {
    target.x1 = x1;
    target.x2 = x2;
    if (target.hires) hires_clip(x1, clip_y1(), x2, clip_y2());
}

/* --- 16:9 and 16:10: what the wide surface shows beyond the sides of the frame buffer --- */

/* Rows to add under what ends at row y (excluded): see PS1_WIDE_BOTTOM. */
static int32_t rows_below(int32_t y) { return y % 240 == 240 - PS1_WIDE_BOTTOM ? PS1_WIDE_BOTTOM : 0; }

/* Fades and sky gradients are untextured quads as wide as the frame buffer, give or take
 * a pixel: on the wide surface they reach its sides, and its bottom. */
static void widen_backdrop(vertex_t *v, uint32_t count) {
    if (count != 4) return;
    for (uint32_t i = 0; i < 4; i++) if (v[i].x < -1 || (v[i].x > 0 && v[i].x < 319) || v[i].x > 321) return;
    for (uint32_t i = 0; i < 4; i++) {
        v[i].x += v[i].x > 0 ? ps1_wide_margin : -ps1_wide_margin;
        v[i].y += rows_below(v[i].y);
    }
}

/* Checkerboards that scroll behind some menus. The game draws, one tile after the
 * other, the columns that show in 320 pixels; here each row goes on to the sides of
 * the wide surface. The pattern repeats every two tiles. */
static struct { paint_t paint[16]; vertex_t v[16][4]; uint32_t count; } row;    /* the last primitives, if they were tiles */

static void end_row(void) {
    const uint32_t n = row.count;
    row.count = 0;
    if (n < 4) return;                                  /* not a pattern */
    const int32_t size = row.v[0][1].x - row.v[0][0].x;
    int32_t first = row.v[0][0].x, last = first;
    for (uint32_t i = 1; i < n; i++) {
        if (row.v[i][0].x < first) first = row.v[i][0].x;
        if (row.v[i][0].x > last) last = row.v[i][0].x;
    }
    for (uint32_t i = 0; i < n; i++) {
        const int32_t x = row.v[i][0].x, step = x < first + 2 * size ? -2 * size : x > last - 2 * size ? 2 * size : 0;
        for (int32_t to = x + step; step && to >= -ps1_wide_margin - size && to <= 320 + ps1_wide_margin; to += step) {
            vertex_t v[4];
            for (uint32_t k = 0; k < 4; k++) { v[k] = row.v[i][k]; v[k].x += to - x; }
            draw_quad(&row.paint[i], v);
        }
    }
}

static bool add_tile(const paint_t *p, const vertex_t v[4]) {
    const int32_t size = v[1].x - v[0].x;
    if (size != v[2].y - v[0].y || size < 24 || size > 32) return false;
    if (row.count) {
        const vertex_t *l = row.v[row.count - 1];
        const int32_t dx = v[0].x - l[0].x;
        if (v[0].y != l[0].y || (dx != size && dx != -size) || row.count == 16) end_row();
    }
    row.paint[row.count] = *p;
    memcpy(row.v[row.count++], v, sizeof(row.v[0]));
    return true;
}

/* Average colour of the part of an illustration around a point, in screen
 * coordinates; what is beyond its sides is a reflection. False where the
 * illustration, one of several layers, is mostly transparent. */
static bool soft_color(const paint_t *p, const vertex_t v[4], int32_t x, int32_t y, vertex_t *out) {
    enum { REACH = 12, STEP = 4 };
    const int32_t w = v[1].x - v[0].x, h = v[2].y - v[0].y;
    vertex_t c = { .x = x, .y = y };
    int32_t n = 0, holes = 0;
    for (int32_t j = -REACH; j <= REACH; j += STEP) {
        int32_t t = y - v[0].y + j;
        t = t < 0 ? 0 : t >= h ? h - 1 : t;
        for (int32_t i = -REACH; i <= REACH; i += STEP) {
            int32_t s = x - v[0].x + i;
            s = s < 0 ? -1 - s : s >= w ? 2 * w - 1 - s : s;
            const uint16_t texel = fetch_texel(p, (uint32_t)(v[0].u + (v[1].u - v[0].u) * s / w),
                                               (uint32_t)(v[0].v + (v[2].v - v[0].v) * t / h));
            if (!texel) { holes++; continue; }
            n++;
            c.r += texel & 31;
            c.g += (texel >> 5) & 31;
            c.b += (texel >> 10) & 31;
        }
    }
    /* 5 bits to 8, modulated by the colour of the quad (128 is neutral), a little darker */
    const int32_t scale = (n ? n : 1) * 128 * 5 / 4;
    c.r = c.r * 8 * (p->raw ? 128 : v[0].r) / scale;
    c.g = c.g * 8 * (p->raw ? 128 : v[0].g) / scale;
    c.b = c.b * 8 * (p->raw ? 128 : v[0].b) / scale;
    *out = c;
    return n > holes;
}

/* An illustration ends at x: the band from there to the side of the wide surface is
 * filled with its colours, out of focus. */
static void draw_soft_side(const paint_t *p, const vertex_t v[4], bool left) {
    enum { CELL = 10, COLUMNS = 6 };
    const paint_t flat = { .shaded = true, .dither = true };
    vertex_t line[2][COLUMNS + 1];
    int32_t solid[2] = { 0, 0 };                        /* points of the line where there is a colour */
    for (int32_t y = v[0].y, n = 0; ; y = y + CELL < v[2].y ? y + CELL : v[2].y, n ^= 1) {
        solid[n] = 0;
        for (int32_t i = 0; i <= COLUMNS; i++) {
            const int32_t d = i * ps1_wide_margin / COLUMNS;
            solid[n] += soft_color(p, v, left ? v[0].x - d : v[1].x + d, y, &line[n][i]);
        }
        const bool visible = y > v[0].y && solid[0] + solid[1] > COLUMNS;       /* a straight edge between two layers */
        for (int32_t i = 0; visible && i < COLUMNS; i++) {
            const vertex_t q[4] = { line[n ^ 1][i], line[n ^ 1][i + 1], line[n][i], line[n][i + 1] };
            draw_quad(&flat, q);
        }
        if (y == v[2].y) return;
    }
}

/* The menus are flat pictures made for 320 pixels. Nothing is stretched: panels and
 * fades that touch a side of the screen reach the new one, checkerboards go on and
 * the colours of full-screen illustrations fade out of focus into the side bands.
 * Everything else stays inside the 320 pixels: the game parks beyond them what is
 * about to slide in. */
static void draw_menu_quad(const paint_t *p, vertex_t v[4]) {
    const int32_t x1 = v[0].x, x2 = v[1].x, w = x2 - x1, h = v[2].y - v[0].y;
    const bool upright = v[2].x == x1 && v[3].x == x2 && v[1].y == v[0].y && v[3].y == v[2].y && w > 0 && h > 0;
    if (upright && add_tile(p, v)) { draw_quad(p, v); return; }
    end_row();

    const bool left = x1 == 0, right = x2 == 319 || x2 == 320;
    if (upright && !p->textured && (left || right)) {
        if (left) v[0].x = v[2].x = -ps1_wide_margin;
        if (right) v[1].x = v[3].x = 320 + ps1_wide_margin;
        draw_quad(p, v);
        return;
    }
    if (upright && p->textured && w >= 64 && h >= 72) {
        if (left) draw_soft_side(p, v, true);
        if (right) draw_soft_side(p, v, false);
    }
    bool outside = false;
    for (int i = 0; i < 4; i++) outside |= v[i].x < 0 || v[i].x > 320;
    if (outside) clip_columns(0, 319);
    draw_quad(p, v);
    if (outside) clip_columns(-ps1_wide_margin, 319 + ps1_wide_margin);
}

/* The far side of a rectangle is not drawn, and its texel can be of another picture: the
 * console stops at the one of the last pixel, more resolution would show a line of it. */
static void last_texel(int32_t from, int32_t to, int32_t pixels, int32_t *low, int32_t *high) {
    if (pixels < 1) return;
    const int32_t last = (2 * (from * pixels + (to - from) * (pixels - 1)) + pixels) / (2 * pixels);     /* rounded */
    if (to > from) *high = last;
    else if (to < from) *low = last;
}

static void draw_polygon(const uint32_t *w) {
    const uint8_t op = (uint8_t)(w[0] >> 24);
    const uint32_t count = (op & 0x08) ? 4 : 3;
    paint_t p = { .shaded = op & 0x10, .textured = op & 0x04, .semi = op & 0x02, .raw = (op & 0x05) == 0x05 };
    vertex_t v[4];
    uint32_t color = w[0], n = 1, page = g.draw_mode;
    for (uint32_t i = 0; i < count; i++) {
        if (p.shaded && i) color = w[n++];
        v[i] = make_vertex(w[n], color);
        add_precision(&v[i], n++);
        if (p.textured) {
            const uint32_t uv = w[n++];
            v[i].u = (int32_t)(uv & 0xFF);
            v[i].v = (int32_t)((uv >> 8) & 0xFF);
            if (i == 0) set_clut(&p, uv >> 16);
            if (i == 1) page = uv >> 16;
        }
    }
    /* A textured polygon also updates the page bits of the draw mode. */
    if (last_row >= VRAM_H && p.textured) page = (page & 0x1FF) | (page & PS1_SECOND_BANK_POLYGON ? PS1_SECOND_BANK_MODE : 0);
    if (p.textured) g.draw_mode = (g.draw_mode & ~0x9FFu) | (page & 0x9FF);
    set_page(&p, g.draw_mode);
    p.dither = (g.draw_mode & 0x200) && (p.shaded || (p.textured && !p.raw));
    if (p.textured) {
        p.u1 = p.u2 = v[0].u;
        p.v1 = p.v2 = v[0].v;
        for (uint32_t i = 1; i < count; i++) {
            if (v[i].u < p.u1) p.u1 = v[i].u;
            if (v[i].u > p.u2) p.u2 = v[i].u;
            if (v[i].v < p.v1) p.v1 = v[i].v;
            if (v[i].v > p.v2) p.v2 = v[i].v;
        }
    }
    if (target.hires && count == 4 && v[0].depth <= 0.0f && v[2].x == v[0].x && v[3].x == v[1].x && v[1].y == v[0].y && v[3].y == v[2].y) {
        const int32_t w = abs(v[1].x - v[0].x), h = abs(v[2].y - v[0].y);
        p.flat = !p.textured || (abs(p.u2 - p.u1 + 1 - w) <= 1 && abs(p.v2 - p.v1 + 1 - h) <= 1);
        if (p.textured && v[2].u == v[0].u && v[1].v == v[0].v) {
            last_texel(v[0].u, v[1].u, w, &p.u1, &p.u2);
            last_texel(v[0].v, v[2].v, h, &p.v1, &p.v2);
        }
    }
    if (packet_sprite && v[0].depth <= 0.0f && ps1_widescreen_view() != PS1_VIEW_MENU) p.flat = true;
    if (ps1_widescreen_story()) p.flat = true;          /* characters and scenery alike: all are cut-outs of a book */
    if (count == 4 && !p.textured && !target.margin) ps1_widescreen_backdrop(v[0].x, v[1].x);
    if (count == 4 && target.menu) { draw_menu_quad(&p, v); return; }
    if ((target.margin || target.to_bottom) && !p.textured) widen_backdrop(v, count);
    if (count == 4) draw_quad(&p, v);
    else if (target.hires) draw_hires(&p, v, 3);
    else draw_triangle(&p, &v[0], &v[1], &v[2]);
}

static void draw_rectangle(const uint32_t *w) {
    static const uint8_t sizes[4] = { 0, 1, 8, 16 };
    const uint8_t op = (uint8_t)(w[0] >> 24);
    paint_t p = { .textured = op & 0x04, .semi = op & 0x02, .raw = (op & 0x05) == 0x05 };
    vertex_t v = make_vertex(w[1], w[0]);
    add_precision(&v, 1);
    uint32_t n = 2, u0 = 0, v0 = 0;
    set_page(&p, g.draw_mode);
    if (p.textured) {
        u0 = w[n] & 0xFF;
        v0 = (w[n] >> 8) & 0xFF;
        set_clut(&p, w[n] >> 16);
        n++;
    }
    int32_t width = sizes[(op >> 3) & 3], height = width;
    if (width == 0) { width = (int32_t)(w[n] & 0x3FF); height = (int32_t)((w[n] >> 16) & 0x1FF); }

    if ((target.margin || target.to_bottom) && !p.textured && v.x <= 0 && v.x + width >= 320) {   /* backdrop, as above */
        v.x -= ps1_wide_margin;
        width += 2 * ps1_wide_margin;
        height += rows_below(v.y + height);
    }

    /* E1h bits 12/13 mirror textured rectangles. */
    const uint32_t du = (g.draw_mode & 0x1000) ? (uint32_t)-1 : 1u;
    const uint32_t dv = (g.draw_mode & 0x2000) ? (uint32_t)-1 : 1u;
    if (g.draw_mode & 0x1000) u0 |= 1;
    if ((target.menu || target.hires) && width > 0 && height > 0) {
        p.flat = true;
        vertex_t q[4] = { v, v, v, v };
        for (int32_t i = 0; i < 4; i++) {
            q[i].x += i & 1 ? width : 0;
            q[i].y += i & 2 ? height : 0;
            q[i].u = (int32_t)u0 + (i & 1 ? (int32_t)du * width : 0);
            q[i].v = (int32_t)v0 + (i & 2 ? (int32_t)dv * height : 0);
        }
        p.u1 = (int32_t)u0 - ((int32_t)du < 0 ? width - 1 : 0);
        p.v1 = (int32_t)v0 - ((int32_t)dv < 0 ? height - 1 : 0);
        p.u2 = p.u1 + width - 1;
        p.v2 = p.v1 + height - 1;
        if (target.menu) draw_menu_quad(&p, q);
        else draw_quad(&p, q);
        return;
    }
    for (int32_t j = 0; j < height; j++) {
        const int32_t y = v.y + j;
        if (y < clip_y1() || y > clip_y2() || line_skipped(y)) continue;
        for (int32_t i = 0; i < width; i++) {
            const int32_t x = v.x + i;
            if (x < clip_x1() || x > clip_x2()) continue;
            plot(&p, x, y, v.r, v.g, v.b, u0 + du * (uint32_t)i, v0 + dv * (uint32_t)j);
        }
    }
}

/* Both end points are drawn. */
static void draw_line(uint8_t op, vertex_t a, vertex_t b) {
    int32_t dx = b.x - a.x, dy = b.y - a.y;
    int32_t steps = dx < 0 ? -dx : dx;
    if (steps < (dy < 0 ? -dy : dy)) steps = dy < 0 ? -dy : dy;
    if (dx >= 1024 || dx <= -1024 || dy >= 512 || dy <= -512) return;
    if (dx < 0) { const vertex_t t = a; a = b; b = t; dx = -dx; dy = -dy; }

    paint_t p = { .shaded = op & 0x10, .semi = op & 0x02 };
    set_page(&p, g.draw_mode);
    p.dither = (g.draw_mode & 0x200) != 0;
    if (target.hires) {                                 /* as thick as a pixel of the PS1 */
        const bool flat = dx >= (dy < 0 ? -dy : dy);
        vertex_t q[4] = { a, b, a, b };
        if (!flat && dy < 0) { q[0] = q[2] = b; q[1] = q[3] = a; }
        if (flat) { q[1].x++; q[3].x++; q[2].y++; q[3].y++; }
        else { q[1].y++; q[3].y++; q[2].x++; q[3].x++; }
        draw_quad(&p, q);
        return;
    }
    const int64_t half = 1 << 15;
    for (int32_t i = 0; i <= steps; i++) {
        const int64_t t = steps ? ((int64_t)i << 16) / steps : 0;
        /* Minor axis rounds down at exactly one half, as the hardware's DDA. */
        const int32_t x = a.x + (int32_t)((dx * t + half - 1) >> 16);
        const int32_t y = a.y + (int32_t)((dy * t + half - 1) >> 16);
        if (x < clip_x1() || x > clip_x2() || y < clip_y1() || y > clip_y2() || line_skipped(y)) continue;
        plot(&p, x, y, a.r + (int32_t)(((b.r - a.r) * t) >> 16), a.g + (int32_t)(((b.g - a.g) * t) >> 16),
             a.b + (int32_t)(((b.b - a.b) * t) >> 16), 0, 0);
    }
}

/* ------------------------------------------------------------------ GP0 -- */

/* Total words of a packet, command included. Polylines are handled apart. */
static uint32_t packet_length(uint8_t op) {
    if (op >= 0x20 && op < 0x40) {                      /* polygons */
        const uint32_t verts = (op & 0x08) ? 4 : 3;
        return 1 + verts * ((op & 0x04) ? 2 : 1) + ((op & 0x10) ? verts - 1 : 0);
    }
    if (op >= 0x40 && op < 0x60) return (op & 0x10) ? 4 : 3;            /* single lines */
    if (op >= 0x60 && op < 0x80)                                        /* rectangles */
        return 2 + ((op & 0x04) ? 1 : 0) + ((op & 0x18) == 0 ? 1 : 0);
    if (op == 0x02) return 3;
    if (op >= 0x80 && op < 0xA0) return 4;
    if (op >= 0xA0 && op < 0xE0) return 3;
    return 1;
}

static void set_rect(uint32_t pos, uint32_t size, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) {
    *x = pos & 0x3FF;
    *y = (pos >> 16) & last_row;
    *w = ((size - 1) & 0x3FF) + 1;                      /* 0 means 1024 */
    *h = (((size >> 16) - 1) & 0x1FF) + 1;              /* 0 means 512 */
}

static void quick_fill(const uint32_t *p) {
    const uint32_t c = p[0];
    const uint16_t v = (uint16_t)(((c >> 3) & 0x1F) | ((c >> 6) & 0x3E0) | ((c >> 9) & 0x7C00));
    const uint32_t x = p[1] & 0x3F0, y = (p[1] >> 16) & 0x1FF;
    const uint32_t w = ((p[2] & 0x3FF) + 15) & ~15u, h = (p[2] >> 16) & 0x1FF;
    const bool all = x == 0 && w >= 320;
    const uint32_t more = all && ps1_widescreen_to_bottom() ? (uint32_t)rows_below((int32_t)(y + h)) : 0;
    if (hires_enabled() && x < 320) {
        if (!extra_drawing) hires_target(HIRES_MAIN, 0);
        hires_fill(all ? -HIRES_MARGIN : (int32_t)x, (int32_t)y, all ? PS1_WIDE_W : (int32_t)w, (int32_t)(h + more), (uint32_t)rgb15(v));
    }
    if (!extra_drawing) hires_vram_changed(vram, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    for (uint32_t j = 0; j < h + more; j++) {
        if (line_skipped((int32_t)(y + j))) continue;
        if (extra_drawing) {
            for (uint32_t i = 0; x == 0 && !target.hires && i < PS1_WIDE_W; i++) extra[extra_next].px[((y + j) & (VRAM_H - 1)) * PS1_WIDE_W + i] = v;
            continue;
        }
        for (uint32_t i = 0; i < w && (j < h || !ps1_wide_margin); i++) *px(x + i, y + j) = v;         /* ignores mask bits */
        if (all && !hires_enabled() && ps1_widescreen_view() != PS1_VIEW_PLAIN)
            for (uint32_t i = 0; i < PS1_WIDE_W; i++) wide[((y + j) & (VRAM_H - 1)) * PS1_WIDE_W + i] = v;
    }
}

/* Pixels of VRAM were replaced by an image: the hardware renderer has to know, and to
 * show them if they belong to the frame buffers. */
static void image_arrived(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!hires_enabled()) return;
    hires_vram_changed(vram, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    if (extra_drawing || x >= 320 || y >= VRAM_H || w * h < 64) return;                 /* the game copies 2 pixels onto themselves as a delay */
    const HiresPaint paint = { .textured = true, .raw = true, .copy = true, .bpp = 2, .u2 = 255, .v2 = 255 };
    hires_target(HIRES_MAIN, 0);
    hires_clip(0, y == 240 || y == 256 ? (int32_t)y : 0, 319, VRAM_H - 1);
    for (uint32_t top = y; top < y + h; top += 256)     /* a texture page at a time */
        for (uint32_t left = x; left < x + w && left < 320; left += 256) {
            const float pw = (float)(x + w - left < 256 ? x + w - left : 256), ph = (float)(y + h - top < 256 ? y + h - top : 256);
            HiresPaint part = paint;
            part.page_x = left;
            part.page_y = top;
            HiresVertex q[4];
            for (int i = 0; i < 4; i++)
                q[i] = (HiresVertex){ (float)left + (i & 1 ? pw : 0.0f), (float)top + (i & 2 ? ph : 0.0f), 0.0f, i & 1 ? pw : 0.0f, i & 2 ? ph : 0.0f, 128, 128, 128 };
            hires_triangle(&part, &q[0]);
            hires_triangle(&part, &q[1]);
        }
    hires_clip(target.x1, clip_y1(), target.x2, clip_y2());
}

/* An image between two steps can replace textures: they are put back after it. Few rows
 * change, out of the megabyte or two of VRAM. */
static struct { uint32_t x, y, w, h; } replaced[64];
static uint32_t replaced_count;
static uint16_t saved_row[VRAM_H * VRAM_BANKS][VRAM_W];
static bool     row_is_saved[VRAM_H * VRAM_BANKS];

static void save_rows(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!extra_drawing) return;
    for (uint32_t j = 0; j < h; j++) {
        const uint32_t to = (y + j) & last_row;
        if (row_is_saved[to]) continue;
        row_is_saved[to] = true;
        memcpy(saved_row[to], px(0, to), sizeof(saved_row[to]));
    }
    const uint32_t n = replaced_count++;
    if (n >= sizeof(replaced) / sizeof(replaced[0])) return;            /* too many: all of VRAM, below */
    replaced[n].x = x;
    replaced[n].y = y;
    replaced[n].w = w;
    replaced[n].h = h;
}

static void restore_rows(void) {
    if (!replaced_count) return;
    for (uint32_t y = 0; y <= last_row; y++)
        if (row_is_saved[y]) memcpy(px(0, y), saved_row[y], sizeof(saved_row[y]));
    memset(row_is_saved, 0, sizeof(row_is_saved));
    if (replaced_count > sizeof(replaced) / sizeof(replaced[0])) hires_vram_changed(vram, 0, 0, VRAM_W, (int32_t)last_row + 1);
    else for (uint32_t i = 0; i < replaced_count; i++)
        hires_vram_changed(vram, (int32_t)replaced[i].x, (int32_t)replaced[i].y, (int32_t)replaced[i].w, (int32_t)replaced[i].h);
    replaced_count = 0;
}

static void copy_vram(const uint32_t *p) {
    uint32_t sx, sy, dx, dy, w, h;
    set_rect(p[1], p[3], &sx, &sy, &w, &h);
    set_rect(p[2], p[3], &dx, &dy, &w, &h);
    save_rows(dx, dy, w, h);
    if (w * h >= 64) look_at(sx, sy);                   /* see image_arrived() */
    for (uint32_t j = 0; j < h; j++) {
        if (sx < dx) for (uint32_t i = w; i-- > 0;) put_masked(dx + i, dy + j, *px(sx + i, sy + j));
        else for (uint32_t i = 0; i < w; i++) put_masked(dx + i, dy + j, *px(sx + i, sy + j));
    }
    image_arrived(dx, dy, w, h);
}

/* copy: the other surface of the image being drawn, instead of VRAM. */
static void select_target(bool copy) {
    const bool other = copy || extra_drawing;
    target.hires = other && hires_enabled();
    target.margin = other && ps1_widescreen_view() != PS1_VIEW_PLAIN ? ps1_wide_margin : 0;
    target.menu = target.margin && ps1_widescreen_view() == PS1_VIEW_MENU;
    target.origin = (copy ? wide : extra_drawing ? extra[extra_next].px : vram) + (other ? PS1_WIDE_MARGIN : 0);
    target.pitch = other ? PS1_WIDE_W : VRAM_W;
    target.x1 = (int32_t)(g.area_tl & 0x3FF);
    target.x2 = (int32_t)(g.area_br & 0x3FF);
    if (target.x1 == 0) target.x1 -= target.margin;
    if (target.x2 == 319) target.x2 += target.margin;
    target.y2 = (int32_t)((g.area_br >> 10) & 0x1FF);
    target.to_bottom = (other || !ps1_wide_margin) && ps1_widescreen_to_bottom();
    if (target.to_bottom) target.y2 += rows_below(target.y2 + 1);
    if (!target.hires) return;
    hires_target(extra_drawing ? HIRES_EXTRA0 + (int)extra_next : HIRES_MAIN, extra_drawing ? clip_y1() / 240 * 240 : 0);
    hires_clip(target.x1, clip_y1(), target.x2, clip_y2());
}

/* The drawing area was moved: its rows now belong, or not, to a wider picture. */
static void area_changed(void) {
    select_target(false);
    if (extra_drawing || (g.area_tl & 0x3FF) != 0) return;
    const bool on = copy_enabled() && ps1_widescreen_view() != PS1_VIEW_PLAIN;
    for (int32_t y = clip_y1(); y <= clip_y2(); y++) wide_row[y] = on;
}

static void draw_primitive(uint8_t op, const uint32_t *p) {
    if (op < 0x40) draw_polygon(p);
    else if (op >= 0x60) draw_rectangle(p);
    else if (op & 0x10) draw_line(op, make_vertex(p[1], p[0]), make_vertex(p[3], p[2]));
    else draw_line(op, make_vertex(p[1], p[0]), make_vertex(p[2], p[0]));
}

/* The word being written belongs to a primitive that only the port draws: VRAM goes
 * without, if it is not what the window shows. */
static bool packet_ours = false;

static void execute_packet(void) {
    const uint32_t *p = g.packet;
    const uint8_t op = (uint8_t)(p[0] >> 24);
    g.state = GP0_COMMAND;
    if (!extra_drawing && (op == 0x02 || (op >= 0x20 && op < 0x80) || (op >= 0xE1 && op <= 0xE6)))
        ps1_menu60_packet(p, g.need);
    if (op == 0x02) { quick_fill(p); return; }
    if (op == 0x1F) { g.irq = true; ps1_raise_interrupt(PS1_IRQ_GPU); return; }
    if (op >= 0x20 && op < 0x80) {
        g.primitives++;
        const bool copy = copy_enabled();
        target.unseen = copy && nobody_looks();
        if (!packet_ours || !copy) draw_primitive(op, p);
        target.unseen = false;
        if (copy) {
            select_target(true);
            if (target.menu && op >= 0x40 && op < 0x60) end_row();
            draw_primitive(op, p);
            select_target(false);
        }
        return;
    }
    if (op >= 0x80 && op < 0xA0) { copy_vram(p); return; }
    if (op >= 0xA0 && op < 0xC0) {
        set_rect(p[1], p[2], &g.in.x, &g.in.y, &g.in.w, &g.in.h);
        g.in.cx = g.in.cy = 0;
        save_rows(g.in.x, g.in.y, g.in.w, g.in.h);
        g.state = GP0_IMAGE_IN;
        g.uploads++;
        return;
    }
    if (op >= 0xC0 && op < 0xE0) {
        set_rect(p[1], p[2], &g.out.x, &g.out.y, &g.out.w, &g.out.h);
        look_at(g.out.x, g.out.y);
        g.out.cx = g.out.cy = 0;
        g.out_active = true;
        return;
    }
    switch (op) {
    case 0xE1: g.draw_mode = p[0] & 0x3FFF; break;
    case 0xE2: g.tex_window = p[0] & 0xFFFFF; break;
    case 0xE3: g.area_tl = p[0] & 0xFFFFF; area_changed(); break;
    case 0xE4: g.area_br = p[0] & 0xFFFFF; area_changed(); break;
    case 0xE5: g.offset = p[0] & 0x3FFFFF; break;
    case 0xE6: g.mask_bits = p[0] & 3; break;
    default: break;                                     /* 0x00, 0x01 and undefined: one-word NOPs */
    }
}

static void image_halfword(uint16_t v) {
    if (g.in.cy >= g.in.h) return;                      /* padding of an odd-sized image */
    put_masked(g.in.x + g.in.cx, g.in.y + g.in.cy, v);
    if (++g.in.cx == g.in.w) { g.in.cx = 0; g.in.cy++; }
}

void ps1_gpu_gp0_write(uint32_t v) { ps1_gpu_gp0_write_vertex(v, NULL); }

void ps1_gpu_gp0_write_from(uint32_t addr, uint32_t v) {
    packet_ours = addr - PS1_EXPANSION < PS1_EXPANSION_SIZE;
    packet_sprite = is_sprite(addr);
    ps1_gpu_gp0_write_vertex(v, ps1_subpixel_on ? ps1_subpixel_find(addr, v) : NULL);
    packet_ours = packet_sprite = false;
}

void ps1_gpu_gp0_write_vertex(uint32_t v, const ps1_precise_t *precise) {
    switch (g.state) {
    case GP0_IMAGE_IN:
        image_halfword((uint16_t)v);
        image_halfword((uint16_t)(v >> 16));
        if (g.in.cy < g.in.h) return;
        g.state = GP0_COMMAND;
        image_arrived(g.in.x, g.in.y, g.in.w, g.in.h);
        return;
    case GP0_POLYLINE: {
        /* Words after the command: v0 (c v)* shaded, v0 v* flat. The terminator
         * takes the place of a colour (shaded) or a vertex (flat) and is only
         * recognised after the first segment. */
        const uint8_t op = (uint8_t)(g.packet[0] >> 24);
        const bool shaded = op & 0x10;
        const uint32_t n = g.have++;                    /* 1 = first vertex */
        const bool is_color = shaded && !(n & 1);
        if (n >= (shaded ? 4u : 3u) && (is_color || !shaded) && (v & 0xF000F000u) == 0x50005000u) {
            g.state = GP0_COMMAND;
            g.primitives++;
            return;
        }
        if (is_color) { g.packet[1] = v; return; }
        const uint32_t color = (shaded && n > 1) ? g.packet[1] : g.packet[0];
        if (n > 1) {
            const vertex_t a = make_vertex(g.line_from, g.line_color), b = make_vertex(v, color);
            draw_line(op, a, b);
            if (copy_enabled()) { select_target(true); draw_line(op, a, b); select_target(false); }
        }
        g.line_from = v;
        g.line_color = color;
        return;
    }
    case GP0_COMMAND: {
        const uint8_t op = (uint8_t)(v >> 24);
        g.packet[0] = v;
        g.have = 1;
        packet_known = 0;
        g.need = packet_length(op);
        if (op >= 0x40 && op < 0x60 && (op & 0x08)) {
            g.state = GP0_POLYLINE;
            return;
        }
        if (g.need > 1) g.state = GP0_PARAMS;
        else execute_packet();
        return;
    }
    case GP0_PARAMS:
        if (precise) { packet_precise[g.have] = *precise; packet_known |= (uint16_t)(1u << g.have); }
        g.packet[g.have++] = v;
        if (g.have == g.need) execute_packet();
        return;
    }
}

static uint16_t readback_halfword(void) {
    uint16_t v = *px(g.out.x + g.out.cx, g.out.y + g.out.cy);
    if (++g.out.cx == g.out.w) {
        g.out.cx = 0;
        if (++g.out.cy == g.out.h) g.out_active = false;
    }
    return v;
}

uint32_t ps1_gpu_gpuread(void) {
    if (g.out_active) {
        uint32_t v = readback_halfword();
        if (g.out_active) v |= (uint32_t)readback_halfword() << 16;
        g.read_latch = v;
    }
    return g.read_latch;
}

/* ---------------------------------------------------- images between steps -- */

static uint8_t  saved_state[sizeof(g)];

void ps1_gpu_extra_begin(void) {
    memcpy(saved_state, &g, sizeof(g));
    extra_drawing = true;
    row.count = 0;
    g.state = GP0_COMMAND;
    select_target(false);
}

void ps1_gpu_extra_end(void) {
    extra[extra_next].y = ((g.area_tl >> 10) & 0x1FF) / 240 * 240;      /* the frame buffer it stands for */
    extra[extra_next].is_wide = target.margin != 0;
    extra_drawing = false;
    memcpy(&g, saved_state, sizeof(g));
    restore_rows();
    select_target(false);
    extra_done = true;
}

/* The image just drawn, if any, goes with the frame on display. */
static void show_extra(void) {
    extra_ready = extra_done;
    if (extra_done) extra_next ^= 1u;
    extra_done = false;
}

/* The hardware renderer was switched on or off: until the game draws again there is
 * only what VRAM contains. */
void ps1_gpu_surfaces_changed(void) {
    static bool was_on = false;
    if (hires_enabled() == was_on) return;
    was_on = hires_enabled();
    extra_ready = extra_done = false;
    memset(wide_row, 0, sizeof(wide_row));
    if (left_out) for (uint32_t y = 0; y < 480; y++) memset(px(0, y), 0, 320 * sizeof(vram[0]));      /* black, not an old picture */
    left_out = false;
    image_arrived(0, 0, 320, 480);
}

/* ------------------------------------------------------------------ GP1 -- */

static void reset_fifo(void) { g.state = GP0_COMMAND; g.have = 0; g.out_active = false; }

void ps1_gpu_reset(void) {
    reset_fifo();
    g.draw_mode = g.tex_window = g.area_tl = g.area_br = g.offset = g.mask_bits = 0;
    g.irq = false;
    g.disabled = true;
    g.dma_dir = g.disp_start = g.mode = 0;
    g.h_range = 0x200 | (0xC00 << 12);
    g.v_range = 0x10 | (0x100 << 10);
    area_changed();
}

void ps1_gpu_gp1_write(uint32_t v) {
    switch ((v >> 24) & 0x3F) {
    case 0x00: ps1_gpu_reset(); break;
    case 0x01: reset_fifo(); break;
    case 0x02: g.irq = false; break;
    case 0x03: g.disabled = v & 1; break;
    case 0x04: g.dma_dir = v & 3; break;
    case 0x05:
        if (g.disp_start == (v & 0x7FFFF)) break;
        g.disp_start = v & 0x7FFFF;
        vblanks_shown = 0;
        show_extra();
        ps1_menu60_flip();
        break;
    case 0x06: g.h_range = v & 0xFFFFFF; break;
    case 0x07: g.v_range = v & 0xFFFFF; break;
    case 0x08: g.mode = v & 0xFF; break;
    default:
        if (((v >> 24) & 0x30) == 0x10) {
            switch (v & 7) {
            case 2: g.read_latch = g.tex_window; break;
            case 3: g.read_latch = g.area_tl; break;
            case 4: g.read_latch = g.area_br; break;
            case 5: g.read_latch = g.offset; break;
            case 7: g.read_latch = 2; break;            /* GPU version */
            default: break;
            }
        }
        break;
    }
}

uint32_t ps1_gpu_gpustat_read(void) {
    const bool interlaced = (g.mode >> 5) & 1;
    const uint32_t lines = ps1_gpu_is_pal() ? 314 : 263;
    const uint32_t line = (uint32_t)(ps1_hw_now() / PS1_CYCLES_PER_LINE % lines);

    uint32_t s = g.draw_mode & 0x7FF;
    s |= g.mask_bits << 11;
    s |= (interlaced ? g.field : 1u) << 13;
    s |= ((g.mode >> 7) & 1) << 14;
    s |= ((g.mode >> 6) & 1) << 16;
    s |= (g.mode & 0x3F) << 17;
    s |= (uint32_t)g.disabled << 23 | (uint32_t)g.irq << 24;

    /* Commands complete as they are written, so the FIFO is always empty. */
    const bool ready_cmd = g.state == GP0_COMMAND, ready_block = !g.out_active;
    s |= (uint32_t)ready_cmd << 26 | (uint32_t)g.out_active << 27 | (uint32_t)ready_block << 28;
    s |= g.dma_dir << 29;
    if (g.dma_dir == 1 || (g.dma_dir == 2 && ready_block) || (g.dma_dir == 3 && g.out_active))
        s |= 1u << 25;
    s |= (interlaced ? g.field : (line & 1)) << 31;
    return s;
}

/* -------------------------------------------------------------- display -- */

static bool   shown_early;                              /* the picture of the next VBlank */
static double shown_fps;

static void scan_out(double fps) {
    shown_fps = fps;
    static uint32_t image[640 * 512];
    static const uint16_t widths[4] = { 256, 320, 512, 640 };
    const uint32_t w = (g.mode & 0x40) ? 368 : widths[g.mode & 3];
    const uint32_t y1 = g.v_range & 0x3FF, y2 = (g.v_range >> 10) & 0x3FF;
    uint32_t h = y2 > y1 ? y2 - y1 : 240;
    if ((g.mode & 0x24) == 0x24) h *= 2;                /* 480-line interlaced */
    if (h > 512) h = 512;
    const uint32_t sx = g.disp_start & 0x3FF, sy = (g.disp_start >> 10) & 0x1FF;

    if (++vblanks_shown == 2 && !extra_ready && ps1_menu60_draw()) show_extra();
    if (vblanks_shown == 1 || (vblanks_shown == 2 && extra_ready)) frame_pacer_new_image();
    if (!g.disabled && !(g.mode & 0x10) && w == 320 && sx == 0) {
        const bool between = extra_ready && vblanks_shown >= 2;
        if (hires_enabled()) {
            const bool is_wide = ps1_wide_margin && (between ? extra[extra_next ^ 1u].is_wide : wide_row[(sy + h / 2) & (VRAM_H - 1)]);
            const int32_t m = is_wide ? ps1_wide_margin : 0;
            hires_present(between ? HIRES_EXTRA0 + (int)(extra_next ^ 1u) : HIRES_MAIN, -m, (int32_t)(between ? extra[extra_next ^ 1u].y : sy),
                          320 + 2 * m, (int32_t)h, m ? ps1_widescreen_aspect() : 4.0 / 3.0, fps);
            return;
        }
        if (between || wide_row[(sy + h / 2) & (VRAM_H - 1)]) {
            const uint32_t left = (uint32_t)(PS1_WIDE_MARGIN - ps1_wide_margin), top = between ? extra[extra_next ^ 1u].y : sy;
            const uint32_t width = 320u + 2u * (uint32_t)ps1_wide_margin;
            for (uint32_t y = 0; y < h; y++) {
                const uint16_t *row = &(between ? extra[extra_next ^ 1u].px : wide)[((top + y) & (VRAM_H - 1)) * PS1_WIDE_W];
                for (uint32_t x = 0; x < width; x++) image[y * width + x] = rgb15(row[left + x]);
            }
            gpu_present_image(image, width, h, ps1_widescreen_aspect(), fps);
            return;
        }
    }
    if (g.disabled) {
        for (uint32_t i = 0; i < w * h; i++) image[i] = 0xFF000000u;
    } else if (g.mode & 0x10) {                         /* 24-bit: 3 bytes per pixel, R first */
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t b = x * 3;
                const uint32_t lo = *px(sx + (b >> 1), sy + y), hi = *px(sx + (b >> 1) + 1, sy + y);
                image[y * w + x] = (((lo | hi << 16) >> ((b & 1) * 8)) & 0xFFFFFF) | 0xFF000000u;
            }
        }
    } else {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) image[y * w + x] = rgb15(*px(sx + x, sy + y));
    }

    static uint32_t last_mode = 0xFFFFFFFFu, logged;
    const uint32_t key = g.mode | (uint32_t)g.disabled << 8;
    if (key != last_mode && logged < 32) {
        printf("[GPU] display %ux%u %s %s start=(%u,%u) uploads=%u prims=%u\n", w, h,
               (g.mode & 0x10) ? "24bpp" : "15bpp", g.disabled ? "off" : "on", sx, sy,
               g.uploads, g.primitives);
        logged++;
    }
    last_mode = key;
    gpu_present_image(image, w, h, 4.0 / 3.0, fps);
}

/* "Now Loading": the game draws it from a function of its own at every VBlank. Without that
 * screen nothing is shown meanwhile, so nothing waits for the display either, and the loading
 * lasts as long as this computer needs: the black picture before it stays for an instant. */
static bool remove_loading;
void ps1_gpu_remove_loading(bool on) { remove_loading = on; }
bool ps1_gpu_loading_removed(void) {
    enum { VBLANK_FUNCTION = 0x8007205C, NOW_LOADING = 0x80012784 };
    return remove_loading && ps1_mem_read32(NULL, VBLANK_FUNCTION) == NOW_LOADING;
}

void ps1_gpu_vblank(double fps) {
    g.field ^= 1;
    if (ps1_gpu_loading_removed()) { shown_early = false; return; }
    if (!shown_early) scan_out(fps);
    shown_early = false;
}

/* A step of a race lasts two VBlanks, and nearly all the work of the host is before the first,
 * although its picture was ready since the end of the last step. Called now and then during
 * that work, this shows it in time: the work can last as long as the whole step. */
void ps1_gpu_present_in_time(void) {
    if (shown_early || vblanks_shown || shown_fps <= 0.0 || extra_drawing) return;
    if (!frame_pacer_due() || ps1_game_state() != GAME_STATE_RACE) return;
    scan_out(shown_fps);
    shown_early = true;
}
