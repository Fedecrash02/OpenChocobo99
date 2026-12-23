/* Memory card in slot 1: a raw 128 KB image (.mcr) on the host, reached both
 * through the serial protocol (ps1_sio.c) and through the kernel's file
 * services, which a real console implements in its BIOS.
 *
 * 16 blocks of 64 frames of 128 bytes. Block 0 is the directory: frame 0 holds
 * "MC", frames 1-15 describe the file blocks. */

#include "ps1_hw.h"
#include <stdio.h>
#include <string.h>

#define FRAME 128u
#define BLOCK 8192u
#define FILE_BLOCKS 15u
#define NAME_LEN 20u

enum { ST_FIRST = 0x51, ST_MIDDLE = 0x52, ST_LAST = 0x53, ST_FREE = 0xA0 };

static struct {
    char     path[512];
    FILE    *file;
    uint8_t  data[PS1_CARD_FRAMES * FRAME];
    bool     fresh;                     /* nothing written since it was inserted */
} card = { .path = "saves/slot1.mcr" };

typedef struct { bool used; uint8_t dir; uint32_t pos; } handle_t;
static handle_t handles[8];
static char     search[NAME_LEN + 1];   /* pattern of firstfile/nextfile */
static uint32_t search_next;

/* ----------------------------------------------------------------- image -- */

static void seal(uint8_t *frame) {
    uint8_t x = 0;
    for (uint32_t i = 0; i < FRAME - 1u; i++) x ^= frame[i];
    frame[FRAME - 1u] = x;
}

static void format_image(void) {
    memset(card.data, 0, sizeof(card.data));
    card.data[0] = 'M';
    card.data[1] = 'C';
    for (uint32_t f = 1; f < 36u; f++) {
        uint8_t *p = card.data + f * FRAME;
        if (f <= FILE_BLOCKS) p[0] = ST_FREE;
        else memset(p, 0xFF, 4);        /* no broken frames */
        p[8] = p[9] = 0xFF;
        seal(p);
    }
    seal(card.data);
    memcpy(card.data + 63u * FRAME, card.data, FRAME);
}

void ps1_memcard_set_path(const char *path) { snprintf(card.path, sizeof(card.path), "%s", path); }

/* Without a usable file there is no card: better than pretending to save. */
bool ps1_memcard_init(void) {
    card.fresh = true;
    card.file = fopen(card.path, "r+b");
    if (card.file) {
        if (fread(card.data, 1, sizeof(card.data), card.file) == sizeof(card.data)) {
            printf("[CARD] slot 1: %s\n", card.path);
            return true;
        }
        printf("[CARD] %s is not a 128 KB card image, slot 1 left empty\n", card.path);
        fclose(card.file);
        card.file = NULL;
        return false;
    }
    format_image();
    card.file = fopen(card.path, "w+b");
    if (!card.file || fwrite(card.data, 1, sizeof(card.data), card.file) != sizeof(card.data) || fflush(card.file)) {
        printf("[CARD] cannot create %s, slot 1 left empty\n", card.path);
        if (card.file) fclose(card.file);
        card.file = NULL;
        return false;
    }
    printf("[CARD] slot 1: new formatted card %s\n", card.path);
    return true;
}

bool ps1_memcard_present(void) { return card.file != NULL; }
bool ps1_memcard_fresh(void) { return card.fresh; }
const uint8_t *ps1_memcard_frame(uint32_t frame) { return card.data + (frame % PS1_CARD_FRAMES) * FRAME; }

bool ps1_memcard_write_frame(uint32_t frame, const uint8_t *src) {
    if (!card.file || frame >= PS1_CARD_FRAMES) return false;
    uint8_t *dst = card.data + frame * FRAME;
    card.fresh = false;
    if (memcmp(dst, src, FRAME) == 0) return true;
    memcpy(dst, src, FRAME);
    if (fseek(card.file, (long)(frame * FRAME), SEEK_SET) || fwrite(dst, 1, FRAME, card.file) != FRAME ||
        fflush(card.file)) {
        printf("[CARD] write error on %s\n", card.path);
        return false;
    }
    return true;
}

void ps1_memcard_touch(void) { card.fresh = false; }
bool ps1_memcard_formatted(void) { return card.data[0] == 'M' && card.data[1] == 'C'; }

/* ------------------------------------------------------------- directory -- */

static uint8_t *entry(uint32_t block) { return card.data + block * FRAME; }        /* 1-15 */
static uint32_t entry_size(uint32_t b) {
    const uint8_t *e = entry(b);
    return e[4] | (uint32_t)e[5] << 8 | (uint32_t)e[6] << 16;
}
/* Links count file blocks from 0; returns 0 after the last one. */
static uint32_t entry_next(uint32_t b) {
    const uint32_t n = entry(b)[8] | (uint32_t)entry(b)[9] << 8;
    return n < FILE_BLOCKS ? n + 1u : 0u;
}

static bool put_entry(uint32_t b, uint8_t state, uint32_t size, uint32_t next, const char *name) {
    uint8_t e[FRAME] = { 0 };
    e[0] = state;
    e[4] = (uint8_t)size;
    e[5] = (uint8_t)(size >> 8);
    e[6] = (uint8_t)(size >> 16);
    e[8] = next ? (uint8_t)(next - 1u) : 0xFF;
    e[9] = next ? 0 : 0xFF;
    if (name) memcpy(e + 10, name, strlen(name));
    seal(e);
    return ps1_memcard_write_frame(b, e);
}

/* "bu00:NAME" names slot 1; anything else is not ours. */
static const char *file_part(const char *path) {
    return strncmp(path, "bu00:", 5) == 0 && card.file && ps1_memcard_formatted() ? path + 5 : NULL;
}

static bool matches(const char *pattern, const uint8_t *name) {
    for (uint32_t i = 0; i <= NAME_LEN; i++) {
        const char c = i < NAME_LEN ? (char)name[i] : 0;
        if (pattern[i] == '*') return true;
        if (pattern[i] == '?' && c) continue;
        if (pattern[i] != c) return false;
        if (!c) return true;
    }
    return true;
}

static uint32_t find(const char *pattern, uint32_t from) {
    for (uint32_t b = from; b <= FILE_BLOCKS; b++)
        if (entry(b)[0] == ST_FIRST && matches(pattern, entry(b) + 10)) return b;
    return 0;
}

static bool create(const char *name, uint32_t blocks) {
    uint32_t chain[FILE_BLOCKS], n = 0;
    if (!*name || strlen(name) > NAME_LEN || find(name, 1)) return false;
    if (blocks == 0) blocks = 1;
    for (uint32_t b = 1; b <= FILE_BLOCKS && n < blocks; b++)
        if ((entry(b)[0] & 0xF0u) == 0xA0u) chain[n++] = b;
    if (n < blocks) return false;
    /* Last block first, so that an interrupted save never leaves a file with
     * a missing tail. */
    for (uint32_t i = blocks; i-- > 0;) {
        const uint8_t state = i == 0 ? ST_FIRST : i == blocks - 1u ? ST_LAST : ST_MIDDLE;
        if (!put_entry(chain[i], state, i ? 0 : blocks * BLOCK, i + 1u < blocks ? chain[i + 1u] : 0, i ? NULL : name))
            return false;
    }
    return true;
}

/* -------------------------------------------------------- kernel services -- */

/* mode: bit 0 read, bit 1 write, bit 9 create, bits 31-16 blocks to create */
int32_t ps1_card_open(const char *path, uint32_t mode) {
    const char *name = file_part(path);
    if (!name) return -1;
    if ((mode & 0x200u) && !create(name, mode >> 16)) return -1;
    const uint32_t b = find(name, 1);
    if (!b) return -1;
    for (int32_t i = 0; i < 8; i++) {
        if (handles[i].used) continue;
        handles[i] = (handle_t){ .used = true, .dir = (uint8_t)b };
        return i;
    }
    return -1;
}

static handle_t *handle(int32_t h) { return h >= 0 && h < 8 && handles[h].used ? &handles[h] : NULL; }

bool ps1_card_close(int32_t h) {
    if (!handle(h)) return false;
    handles[h].used = false;
    return true;
}

/* Transfers go by whole frames, like the hardware. */
int32_t ps1_card_transfer(int32_t h, uint8_t *buf, uint32_t len, bool write) {
    handle_t *f = handle(h);
    if (!f || !card.file || len % FRAME || f->pos % FRAME) return -1;
    if (f->pos + len > entry_size(f->dir)) return -1;
    for (uint32_t done = 0; done < len; done += FRAME, f->pos += FRAME) {
        uint32_t b = f->dir;
        for (uint32_t i = f->pos / BLOCK; i && b; i--) b = entry_next(b);
        if (!b) return -1;
        const uint32_t frame = b * (BLOCK / FRAME) + f->pos % BLOCK / FRAME;
        if (!write) memcpy(buf + done, ps1_memcard_frame(frame), FRAME);
        else if (!ps1_memcard_write_frame(frame, buf + done)) return -1;
    }
    return (int32_t)len;
}

bool ps1_card_erase(const char *path) {
    const char *name = file_part(path);
    uint32_t b = name ? find(name, 1) : 0;
    if (!b) return false;
    for (uint32_t guard = 0; b && guard < FILE_BLOCKS; guard++) {
        const uint32_t next = entry_next(b);
        uint8_t e[FRAME];
        memcpy(e, entry(b), FRAME);
        e[0] = (uint8_t)(0xA0u | (e[0] & 0x0Fu));       /* deleted, contents kept */
        seal(e);
        if (!ps1_memcard_write_frame(b, e)) return false;
        b = next;
    }
    return true;
}

/* DIRENTRY: name[20], attribute, size, next, head, system[4] */
bool ps1_card_next_file(uint8_t out[40]) {
    const uint32_t b = card.file && ps1_memcard_formatted() && search_next ? find(search, search_next) : 0;
    if (!b) { search_next = 0; return false; }
    search_next = b + 1u;
    memset(out, 0, 40);
    memcpy(out, entry(b) + 10, NAME_LEN);
    memcpy(out + 24, entry(b) + 4, 4);
    out[32] = (uint8_t)b;
    return true;
}

bool ps1_card_first_file(const char *path, uint8_t out[40]) {
    const char *pattern = file_part(path);
    if (!pattern) return false;
    snprintf(search, sizeof(search), "%s", *pattern ? pattern : "*");
    search_next = 1;
    return ps1_card_next_file(out);
}
