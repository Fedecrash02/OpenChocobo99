#include "ps1_menu60.h"
#include "ps1_game.h"
#include "ps1_hw.h"
#include <stdlib.h>
#include <string.h>

#define MAX_WORDS   16384u
#define MAX_PACKETS 2048u
#define MAX_MOVE    64                          /* pixels per step: farther than this is another object */
#define PATTERN_MIN 16u                         /* copies of an object that make a pattern, as in a checkerboard */

typedef struct { uint16_t at, words; } packet_t;

/* What moves as one: a polygon, a line, or consecutive rectangles (a line of text).
 * Two units with the same key are the same object, or copies of it. */
typedef struct { uint32_t key; uint16_t first, count; int16_t x, y; bool taken; } unit_t;

/* A pattern moves as one, and its copies enter at one side and leave from the other.
 * They are all alike, so that the nearest one in the step before may be another: the
 * movement is the shortest that most of them agree on. */
typedef struct { uint32_t key; int32_t dx, dy; } pattern_t;

typedef struct {
    uint32_t word[MAX_WORDS];
    packet_t packet[MAX_PACKETS];
    unit_t   unit[MAX_PACKETS];
    uint32_t words, packets, units;
    bool     bad;                               /* too long: not usable */
} frame_t;

static bool     g_enabled = false;
static frame_t *g_shown, *g_next;               /* on display, just drawn by the game */
static pattern_t g_pattern[8];
static uint32_t g_patterns;

void ps1_menu60_enable(bool on) {
    if (on && !g_shown) g_shown = calloc(1, sizeof(frame_t));
    if (on && !g_next) g_next = calloc(1, sizeof(frame_t));
    g_enabled = on && g_shown && g_next;
}

bool ps1_menu60_active(void) { return g_enabled && ps1_game_in_menu(); }

/* ---------------------------------------------------------------- packets -- */

static int32_t sext11(uint32_t v) { return (int32_t)((v & 0x7FF) ^ 0x400) - 0x400; }

static bool is_polygon(uint32_t op) { return op >= 0x20 && op < 0x40; }
static bool is_line(uint32_t op) { return op >= 0x40 && op < 0x60; }
static bool is_rectangle(uint32_t op) { return op >= 0x60 && op < 0x80; }

/* Position in the packet of vertex i, or 0. */
static uint32_t vertex_at(uint32_t op, uint32_t i) {
    if (is_polygon(op)) {
        const uint32_t step = 1u + ((op & 0x04) ? 1u : 0u) + ((op & 0x10) ? 1u : 0u);
        return i < ((op & 0x08) ? 4u : 3u) ? 1u + i * step : 0;
    }
    if (is_line(op)) return i < 2u ? 1u + i * ((op & 0x10) ? 2u : 1u) : 0;
    return is_rectangle(op) && i == 0 ? 1u : 0;
}

/* Position of colour i, or 0xFF. The first is in the command word. */
static uint32_t color_at(uint32_t op, uint32_t i) {
    if (i == 0) return 0;
    return (op & 0x10) && !is_rectangle(op) && vertex_at(op, i) ? vertex_at(op, i) - 1u : 0xFFu;
}

static uint32_t hash(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u + (h >> 15); }

/* Everything that tells an object apart, except where it is and, if it has a texture,
 * its colour. */
static uint32_t packet_key(const uint32_t *w, bool with_color) {
    const uint32_t op = w[0] >> 24;
    uint32_t h = hash(2166136261u, op);
    if (is_polygon(op) && (op & 0x04))
        for (uint32_t i = 0; vertex_at(op, i); i++)     /* palette and page come with the first two; then, garbage */
            h = hash(h, w[vertex_at(op, i) + 1u] & (i < 2u ? 0xFFFFFFFFu : 0xFFFFu));
    else if (is_rectangle(op)) {
        if (op & 0x04) h = hash(h, w[2]);
        if (!(op & 0x18)) h = hash(h, w[(op & 0x04) ? 3 : 2]);
    }
    if (with_color && !(op & 0x04))
        for (uint32_t i = 0; color_at(op, i) != 0xFFu; i++) h = hash(h, w[color_at(op, i)]);
    return h;
}

void ps1_menu60_packet(const uint32_t *words, uint32_t count) {
    if (!ps1_menu60_active()) return;
    frame_t *f = g_next;
    if (f->words + count > MAX_WORDS || f->packets == MAX_PACKETS) { f->bad = true; return; }
    f->packet[f->packets++] = (packet_t){ (uint16_t)f->words, (uint16_t)count };
    memcpy(&f->word[f->words], words, count * sizeof(uint32_t));
    f->words += count;
}

void ps1_menu60_flip(void) {
    if (!g_enabled) return;
    frame_t *f = g_shown;
    g_shown = g_next;
    g_next = f;
    f->words = f->packets = f->units = 0;
    f->bad = false;
}

/* ---------------------------------------------------------------- pairing -- */

static const uint32_t *packet(const frame_t *f, uint32_t i) { return &f->word[f->packet[i].at]; }

static void find_units(frame_t *f) {
    f->units = 0;
    bool open = false;                          /* the last unit can take another rectangle */
    for (uint32_t i = 0; i < f->packets; i++) {
        const uint32_t *w = packet(f, i), op = w[0] >> 24;
        if (op < 0x20 || op >= 0x80) continue;  /* drawing modes do not break a line of text */
        const int32_t x = sext11(w[1]), y = sext11(w[1] >> 16);
        const uint32_t at = vertex_at(op, 0);
        if (is_rectangle(op) && open) {
            unit_t *u = &f->unit[f->units - 1u];
            if (sext11(packet(f, u->first)[1] >> 16) == y) {
                u->key = hash(hash(u->key, packet_key(w, true)), (uint32_t)(x - u->x));
                u->count = (uint16_t)(i + 1u - u->first);
                continue;
            }
        }
        f->unit[f->units++] = (unit_t){ packet_key(w, true), (uint16_t)i, 1, (int16_t)sext11(w[at]), (int16_t)sext11(w[at] >> 16), false };
        open = is_rectangle(op);
    }
}

static void find_patterns(const frame_t *now, const frame_t *before) {
    g_patterns = 0;
    static uint16_t votes[2 * MAX_MOVE + 1][2 * MAX_MOVE + 1];
    for (uint32_t k = 0; k < now->units && g_patterns < 8u; k++) {
        const unit_t *u = &now->unit[k];
        uint32_t copies = 0;
        bool seen = false;
        for (uint32_t i = 0; i < g_patterns && !seen; i++) seen = g_pattern[i].key == u->key;
        for (uint32_t i = k; i < now->units && !seen; i++) copies += now->unit[i].key == u->key;
        if (copies < PATTERN_MIN) continue;
        memset(votes, 0, sizeof(votes));
        for (uint32_t j = 0; j < before->units; j++) {
            const unit_t *b = &before->unit[j];
            if (b->key != u->key) continue;
            for (uint32_t i = k; i < now->units; i++) {
                const unit_t *a = &now->unit[i];
                const int32_t x = a->x - b->x, y = a->y - b->y;
                if (a->key == u->key && abs(x) <= MAX_MOVE && abs(y) <= MAX_MOVE) votes[y + MAX_MOVE][x + MAX_MOVE]++;
            }
        }
        int32_t shortest = 2 * MAX_MOVE + 1;
        pattern_t p = { u->key, 0, 0 };
        for (int32_t y = -MAX_MOVE; y <= MAX_MOVE; y++)
            for (int32_t x = -MAX_MOVE; x <= MAX_MOVE; x++) {
                if (votes[y + MAX_MOVE][x + MAX_MOVE] * 2u < copies || abs(x) + abs(y) >= shortest) continue;
                shortest = abs(x) + abs(y);
                p.dx = x;
                p.dy = y;
            }
        if (shortest <= 2 * MAX_MOVE) g_pattern[g_patterns++] = p;
    }
}

static const pattern_t *pattern_of(const unit_t *u) {
    for (uint32_t i = 0; i < g_patterns; i++) if (g_pattern[i].key == u->key) return &g_pattern[i];
    return NULL;
}

/* The nearest object with the same key in the step before; for a panel or a fade that
 * changed its colour, the one in the same place. */
static const unit_t *find_before(const frame_t *now, const unit_t *u, frame_t *before) {
    unit_t *best = NULL;
    int32_t nearest = 2 * MAX_MOVE + 1;
    for (uint32_t i = 0; i < before->units; i++) {
        unit_t *b = &before->unit[i];
        if (b->taken || b->key != u->key || b->count != u->count) continue;
        const int32_t dx = abs(b->x - u->x), dy = abs(b->y - u->y);
        if (dx > MAX_MOVE || dy > MAX_MOVE || dx + dy >= nearest) continue;
        nearest = dx + dy;
        best = b;
    }
    const uint32_t *w = packet(now, u->first), op = w[0] >> 24;
    if (!best && !(op & 0x04) && u->count == 1) {
        const uint32_t shape = packet_key(w, false);
        for (uint32_t i = 0; i < before->units && !best; i++) {
            unit_t *b = &before->unit[i];
            if (!b->taken && b->count == 1 && b->x == u->x && b->y == u->y && packet_key(packet(before, b->first), false) == shape) best = b;
        }
    }
    if (best) best->taken = true;
    return best;
}

/* Sends packet w, halfway to the same packet of the step before. */
static void send(const uint32_t *w, const uint32_t *b, uint32_t count) {
    const uint32_t op = w[0] >> 24;
    uint32_t out[16];
    ps1_precise_t half[16];
    bool moved[16] = { false };
    memcpy(out, w, count * sizeof(uint32_t));
    for (uint32_t i = 0, at; b && (at = color_at(op, i)) != 0xFFu; i++)
        out[at] = (w[at] & 0xFF000000u) + (((w[at] ^ b[at]) & 0xFEFEFEu) >> 1) + (w[at] & b[at] & 0xFFFFFFu);
    for (uint32_t i = 0, at; b && (at = vertex_at(op, i)) != 0; i++) {
        const int32_t x = sext11(w[at]), y = sext11(w[at] >> 16), px = sext11(b[at]), py = sext11(b[at] >> 16);
        if (x == px && y == py) continue;
        moved[at] = true;
        half[at] = (ps1_precise_t){ (float)(x + px) * 0.5f, (float)(y + py) * 0.5f, 0.0f };
        out[at] = ((uint32_t)(x - (x - px) / 2) & 0xFFFFu) | (uint32_t)(y - (y - py) / 2) << 16;
    }
    for (uint32_t i = 0; i < count; i++) ps1_gpu_gp0_write_vertex(out[i], moved[i] ? &half[i] : NULL);
}

/* The colours of u in the step before: they tell the squares of a checkerboard apart. A
 * copy that has just come in takes them from another of the same colour. */
static const uint32_t *colors_before(const unit_t *u, const pattern_t *p) {
    const uint32_t color = packet(g_next, u->first)[0];
    const unit_t *a = u;
    for (uint32_t i = 0; i <= g_next->units; a = &g_next->unit[i++]) {
        if (a->key != u->key || packet(g_next, a->first)[0] != color) continue;
        for (uint32_t j = 0; j < g_shown->units; j++) {
            const unit_t *b = &g_shown->unit[j];
            if (b->key == u->key && b->x == a->x - p->dx && b->y == a->y - p->dy) return packet(g_shown, b->first);
        }
    }
    return packet(g_next, u->first);
}

/* The packet of u as it was, or would have been, in the step before. */
static void move_back(const unit_t *u, const pattern_t *p, uint32_t *out) {
    const uint32_t *w = packet(g_next, u->first), *c = colors_before(u, p), op = w[0] >> 24;
    memcpy(out, w, g_next->packet[u->first].words * sizeof(uint32_t));
    for (uint32_t i = 0, at; (at = color_at(op, i)) != 0xFFu; i++) out[at] = c[at];
    for (uint32_t i = 0, at; (at = vertex_at(op, i)) != 0; i++)
        out[at] = ((uint32_t)(sext11(w[at]) - p->dx) & 0xFFFFu) | (uint32_t)(sext11(w[at] >> 16) - p->dy) << 16;
}

bool ps1_menu60_draw(void) {
    if (!ps1_menu60_active() || g_shown->bad || g_next->bad || !g_shown->packets || !g_next->packets) return false;
    if (g_shown->words == g_next->words && !memcmp(g_shown->word, g_next->word, g_next->words * sizeof(uint32_t))) return false;
    find_units(g_shown);
    find_units(g_next);
    if (!g_shown->units || !g_next->units) return false;
    find_patterns(g_next, g_shown);
    ps1_gpu_extra_begin();
    uint32_t i = 0;
    for (uint32_t k = 0; k < g_next->units; k++) {
        const unit_t *u = &g_next->unit[k];
        for (; i < u->first; i++) send(packet(g_next, i), NULL, g_next->packet[i].words);
        const pattern_t *pattern = u->count == 1 ? pattern_of(u) : NULL;
        if (pattern) {
            uint32_t back[16];
            move_back(u, pattern, back);
            send(packet(g_next, i), back, g_next->packet[i].words);
            i++;
            continue;
        }
        const unit_t *b = find_before(g_next, u, g_shown);
        for (uint32_t j = b ? b->first : 0; i < (uint32_t)u->first + u->count; i++, j++) {
            const uint32_t *w = packet(g_next, i), *p = b ? packet(g_shown, j) : NULL;
            const bool same = p && p[0] >> 24 == w[0] >> 24;
            send(w, same && w[0] >> 24 >= 0x20 && w[0] >> 24 < 0x80 ? p : NULL, g_next->packet[i].words);
        }
    }
    for (; i < g_next->packets; i++) send(packet(g_next, i), NULL, g_next->packet[i].words);
    ps1_gpu_extra_end();
    return true;
}
