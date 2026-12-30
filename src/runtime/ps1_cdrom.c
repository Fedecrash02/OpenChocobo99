/* PS1 CD-ROM controller (0x1F801800-0x1F801803) and disc image access.
 *
 * Commands answer through a queue of (due time, INTn, response) entries. An
 * entry is only delivered once the guest has acknowledged the previous INT,
 * which is what keeps INT1/INT2/INT3 ordered and prevents IRQ storms. */
#include "ps1_hw.h"
#include "formats/iso9660.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAW_SECTOR   2352u
#define USER_SECTOR  2048u
#define SECTOR_1X    (PS1_CPU_HZ / 75u)
/* Delay of the answer to a command, INT3, of the end of Pause, INT2, and of the head.
 * The menus load the next screens in the background, and the game waits for these
 * answers with interrupts off: on the console the image stops for 1 to 3 steps each
 * time. With Fast Loading the drive answers at once and reads data 16 times faster. */
#define ACK_DELAY    (is_fast() ? 2000u : 50401u)
#define PAUSE_DELAY  (is_fast() ? 2000u : PS1_CPU_HZ / 30u)
#define SEEK_DELAY   (is_fast() ? 2000u : PS1_CPU_HZ / 50u)
#define FAST_SECTOR  (SECTOR_1X / 32u)
#define QUEUE_LEN    8

#define STAT_MOTOR 0x02
#define STAT_READ  0x20
#define STAT_SEEK  0x40

/* ---------------------------------------------------------------- image -- */

static struct {
    FILE    *file;
    uint32_t sector_size;       /* 2352 (raw) or 2048 (cooked ISO) */
    uint32_t sectors;
    bool     tried;
    char     override_path[1024];
} disc;

static int seek64(FILE *f, uint64_t off, int whence) {
#ifdef _WIN32
    return _fseeki64(f, (long long)off, whence);
#else
    return fseeko(f, (off_t)off, whence);
#endif
}

static uint64_t tell64(FILE *f) {
#ifdef _WIN32
    return (uint64_t)_ftelli64(f);
#else
    return (uint64_t)ftello(f);
#endif
}

static uint8_t to_bcd(uint32_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static uint32_t from_bcd(uint8_t v) { return (uint32_t)(v >> 4) * 10 + (v & 15); }

static bool has_sync(const uint8_t *s) {
    if (s[0] != 0 || s[11] != 0) return false;
    for (int i = 1; i < 11; i++) if (s[i] != 0xFF) return false;
    return true;
}

/* The sector format is decided from the contents, never from the extension:
 * raw images carry the 12-byte sync pattern and a header whose MSF matches the
 * position; cooked images carry the ISO9660 descriptor at 16*2048. */
static uint32_t probe_format(FILE *f, uint64_t size) {
    uint8_t b[16];
    if (size % RAW_SECTOR == 0 && size > 17u * RAW_SECTOR &&
        seek64(f, 16u * RAW_SECTOR, SEEK_SET) == 0 && fread(b, 1, 16, f) == 16 &&
        has_sync(b) && b[12] == 0x00 && b[13] == 0x02 && b[14] == 0x16 && b[15] == 2)
        return RAW_SECTOR;
    if (size % USER_SECTOR == 0 && size > 17u * USER_SECTOR &&
        seek64(f, 16u * USER_SECTOR, SEEK_SET) == 0 && fread(b, 1, 6, f) == 6 &&
        memcmp(b + 1, "CD001", 5) == 0)
        return USER_SECTOR;
    return 0;
}

/* Resolves the first FILE entry of a .cue sheet, relative to the sheet. */
static bool resolve_cue(const char *cue, char *out, size_t out_size) {
    FILE *f = fopen(cue, "r");
    if (!f) return false;
    char line[1024];
    bool ok = false;
    while (!ok && fgets(line, sizeof(line), f)) {
        char *a = strchr(line, '"'), *b = a ? strchr(a + 1, '"') : NULL;
        if (!b || !strstr(line, "FILE")) continue;
        *b = '\0';
        const char *s1 = strrchr(cue, '/'), *s2 = strrchr(cue, '\\');
        const char *slash = s1 > s2 ? s1 : s2;
        int dir = slash ? (int)(slash - cue) + 1 : 0;
        ok = snprintf(out, out_size, "%.*s%s", dir, cue, a + 1) < (int)out_size;
    }
    fclose(f);
    return ok;
}

static bool try_open(const char *path) {
    char resolved[1100];
    size_t n = strlen(path);
    if (n > 4 && (strcmp(path + n - 4, ".cue") == 0 || strcmp(path + n - 4, ".CUE") == 0)) {
        if (!resolve_cue(path, resolved, sizeof(resolved))) return false;
        path = resolved;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    seek64(f, 0, SEEK_END);
    uint64_t size = tell64(f);
    uint32_t format = probe_format(f, size);
    if (!format) {
        printf("[CD] %s: unrecognised image (not MODE2/2352 nor ISO/2048), skipped\n", path);
        fclose(f);
        return false;
    }
    disc.file = f;
    disc.sector_size = format;
    disc.sectors = (uint32_t)(size / format);
    printf("[CD] image: %s (%u bytes/sector, %u sectors)\n", path, format, disc.sectors);
    if (format == USER_SECTOR)
        printf("[CD] warning: cooked ISO has no XA subheaders; FMV video plays, XA audio is lost\n");
    return true;
}

void ps1_cdrom_set_image(const char *path) {
    snprintf(disc.override_path, sizeof(disc.override_path), "%s", path ? path : "");
}

static bool ensure_open(void) {
    static const char *const paths[] = {
        "Chocobo Racing.bin",
        "../Chocobo Racing.bin",
        "../../Chocobo Racing.bin",
    };
    if (disc.file) return true;
    if (disc.tried) return false;
    disc.tried = true;
    if (disc.override_path[0]) {
        if (try_open(disc.override_path)) return true;
        printf("[CD] cannot use --disc %s, trying default locations\n", disc.override_path);
    }
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++)
        if (try_open(paths[i])) return true;
    printf("[CD] ERROR: no disc image found\n");
    return false;
}

static bool read_raw_sector(uint32_t lba, uint8_t *raw) {
    if (!ensure_open() || lba >= disc.sectors) return false;
    if (seek64(disc.file, (uint64_t)lba * disc.sector_size, SEEK_SET) != 0) return false;
    if (disc.sector_size == RAW_SECTOR) return fread(raw, 1, RAW_SECTOR, disc.file) == RAW_SECTOR;

    /* Cooked fallback: rebuild sync, header and a plain data subheader. */
    memset(raw, 0, RAW_SECTOR);
    memset(raw + 1, 0xFF, 10);
    uint32_t p = lba + 150;
    raw[12] = to_bcd(p / 4500);
    raw[13] = to_bcd(p / 75 % 60);
    raw[14] = to_bcd(p % 75);
    raw[15] = 2;
    raw[18] = raw[22] = 0x08;
    return fread(raw + 24, 1, USER_SECTOR, disc.file) == USER_SECTOR;
}

static bool read_user_sector(void *user, uint32_t lba, uint8_t *data) {
    uint8_t raw[RAW_SECTOR];
    if (!read_raw_sector(lba, raw)) return false;
    memcpy(data, raw + 24, USER_SECTOR);
    return true;
}

uint8_t *ps1_cdrom_load_file(const char *name, uint32_t *size) {
    uint32_t lba;
    if (!iso_find(read_user_sector, NULL, name, &lba, size)) return NULL;
    const uint32_t sectors = (*size + USER_SECTOR - 1) / USER_SECTOR;
    uint8_t *data = malloc((size_t)sectors * USER_SECTOR);
    for (uint32_t i = 0; data && i < sectors; i++) {
        if (read_user_sector(NULL, lba + i, data + (size_t)i * USER_SECTOR)) continue;
        free(data);
        return NULL;
    }
    return data;
}

/* ----------------------------------------------------------- controller -- */

typedef struct {
    uint64_t due;
    uint8_t  irq, len, data[8];
} response_t;

static struct {
    uint8_t  index, stat, mode;
    uint8_t  irq_enable, irq_flag;
    uint8_t  param[16], param_count;
    uint8_t  resp[16], resp_pos, resp_len;
    response_t queue[QUEUE_LEN];
    int      queued;

    uint8_t  filter_file, filter_chan;
    uint32_t setloc;
    bool     setloc_pending;

    bool     reading;
    uint32_t read_lba;
    uint64_t next_sector;

    uint8_t  sector[RAW_SECTOR];        /* latest sector from the drive */
    bool     sector_pending;            /* INT1 for it not delivered yet */
    uint64_t sector_due;
    uint8_t  data[RAW_SECTOR];          /* sector announced by the last INT1 */
    uint16_t fifo_pos, fifo_end;
    uint64_t unread_until;              /* Fast Loading: the game has not read it yet, wait no longer than this */
    uint8_t  last_header[8];

    bool     muted;
    uint8_t  volume[4];                 /* written, not applied yet */

    uint32_t delivered, xa, lost;
} cd;

static bool g_fast = false;
void ps1_cdrom_fast_loading(bool on) { g_fast = on; }
bool ps1_cdrom_is_fast(void) { return g_fast; }

/* Modes with XA audio, and its filter, are for movies and speech: they follow the clock. */
static bool is_fast(void) { return g_fast && !(cd.mode & 0x48); }

static uint64_t sector_cycles(void) { return is_fast() ? FAST_SECTOR : (cd.mode & 0x80) ? SECTOR_1X / 2 : SECTOR_1X; }

static void queue_response(uint64_t delay, uint8_t irq, const uint8_t *data, uint8_t len) {
    if (cd.queued == QUEUE_LEN) return;
    response_t *r = &cd.queue[cd.queued++];
    r->due = ps1_hw_now() + delay;
    r->irq = irq;
    r->len = len;
    memcpy(r->data, data, len);
}

static void queue_stat(uint64_t delay, uint8_t irq) { queue_response(delay, irq, &cd.stat, 1); }

static void raise_int(uint8_t irq, const uint8_t *data, uint8_t len) {
    memcpy(cd.resp, data, len);
    cd.resp_pos = 0;
    cd.resp_len = len;
    cd.irq_flag = irq;
    if (cd.irq_flag & cd.irq_enable) ps1_raise_interrupt(PS1_IRQ_CDROM);
}

static void stop_reading(void) {
    if (cd.reading)
        printf("[CD] stream stop lba=%u delivered=%u xa=%u lost=%u\n",
               cd.read_lba, cd.delivered, cd.xa, cd.lost);
    cd.reading = false;
    cd.sector_pending = false;
    cd.stat = STAT_MOTOR;
}

static void start_reading(uint8_t command) {
    uint64_t delay = sector_cycles();
    if (cd.setloc_pending) {
        if (cd.setloc != cd.read_lba) delay += SEEK_DELAY;
        cd.read_lba = cd.setloc;
        cd.setloc_pending = false;
    }
    static uint32_t logged;
    if (logged++ < 16)
        printf("[CD] Read%c lba=%u mode=%02X filter=%u:%u\n", command == 0x1B ? 'S' : 'N',
               cd.read_lba, cd.mode, cd.filter_file, cd.filter_chan);
    cd.reading = true;
    cd.sector_pending = false;
    cd.delivered = cd.xa = cd.lost = 0;
    ps1_xa_reset();
    cd.stat = STAT_MOTOR | STAT_SEEK;
    cd.next_sector = ps1_hw_now() + ACK_DELAY + delay;
}

static void execute(uint8_t command) {
    uint8_t r[8];
    const uint8_t *p = cd.param;
    const uint8_t n = cd.param_count;
    cd.param_count = 0;

    switch (command) {
    case 0x01: queue_stat(ACK_DELAY, 3); break;                          /* Getstat */
    case 0x02:                                                           /* Setloc */
        if (n >= 3) {
            uint32_t lba = (from_bcd(p[0]) * 60 + from_bcd(p[1])) * 75 + from_bcd(p[2]);
            cd.setloc = lba >= 150 ? lba - 150 : 0;
            cd.setloc_pending = true;
        }
        queue_stat(ACK_DELAY, 3);
        break;
    case 0x06: case 0x1B:                                                /* ReadN / ReadS */
        queue_stat(ACK_DELAY, 3);
        start_reading(command);
        break;
    case 0x08: case 0x09: {                                              /* Stop / Pause */
        uint64_t second = cd.reading ? PAUSE_DELAY : 7000;
        queue_stat(ACK_DELAY, 3);
        stop_reading();
        if (command == 0x08) cd.stat = 0;
        queue_stat(ACK_DELAY + second, 2);
        break;
    }
    case 0x07: case 0x0A:                                                /* MotorOn / Init */
        queue_stat(ACK_DELAY, 3);
        stop_reading();
        if (command == 0x0A) cd.mode = 0x20;
        queue_stat(ACK_DELAY * 3, 2);
        break;
    case 0x0B: case 0x0C:                                                /* Mute / Demute */
        cd.muted = command == 0x0B;
        queue_stat(ACK_DELAY, 3);
        break;
    case 0x0D:                                                           /* Setfilter */
        if (n >= 2) { cd.filter_file = p[0]; cd.filter_chan = p[1]; }
        queue_stat(ACK_DELAY, 3);
        break;
    case 0x0E:                                                           /* Setmode */
        if (n >= 1) cd.mode = p[0];
        queue_stat(ACK_DELAY, 3);
        break;
    case 0x0F:                                                           /* Getparam */
        r[0] = cd.stat; r[1] = cd.mode; r[2] = 0; r[3] = cd.filter_file; r[4] = cd.filter_chan;
        queue_response(ACK_DELAY, 3, r, 5);
        break;
    case 0x10: queue_response(ACK_DELAY, 3, cd.last_header, 8); break;   /* GetlocL */
    case 0x11: {                                                         /* GetlocP */
        uint32_t rel = cd.read_lba, abs = cd.read_lba + 150;
        r[0] = 1; r[1] = 1;
        r[2] = to_bcd(rel / 4500); r[3] = to_bcd(rel / 75 % 60); r[4] = to_bcd(rel % 75);
        r[5] = to_bcd(abs / 4500); r[6] = to_bcd(abs / 75 % 60); r[7] = to_bcd(abs % 75);
        queue_response(ACK_DELAY, 3, r, 8);
        break;
    }
    case 0x13:                                                           /* GetTN */
        r[0] = cd.stat; r[1] = 1; r[2] = 1;
        queue_response(ACK_DELAY, 3, r, 3);
        break;
    case 0x14: {                                                         /* GetTD */
        ensure_open();
        uint32_t pos = (n >= 1 && p[0] == 0) ? disc.sectors + 150 : 150;
        r[0] = cd.stat; r[1] = to_bcd(pos / 4500); r[2] = to_bcd(pos / 75 % 60);
        queue_response(ACK_DELAY, 3, r, 3);
        break;
    }
    case 0x15: case 0x16:                                                /* SeekL / SeekP */
        queue_stat(ACK_DELAY, 3);
        stop_reading();
        if (cd.setloc_pending) { cd.read_lba = cd.setloc; cd.setloc_pending = false; }
        queue_stat(ACK_DELAY + SEEK_DELAY, 2);
        break;
    case 0x19:                                                           /* Test */
        r[0] = 0x94; r[1] = 0x09; r[2] = 0x19; r[3] = 0xC0;
        queue_response(ACK_DELAY, 3, r, 4);
        break;
    case 0x1A: {                                                         /* GetID */
        static const uint8_t id[8] = { 0x02, 0x00, 0x20, 0x00, 'S', 'C', 'E', 'A' };
        queue_stat(ACK_DELAY, 3);
        queue_response(ACK_DELAY * 2, 2, id, 8);
        break;
    }
    case 0x1E:                                                           /* ReadTOC */
        queue_stat(ACK_DELAY, 3);
        queue_stat(PS1_CPU_HZ / 2, 2);
        break;
    default:
        printf("[CD] unimplemented command 0x%02X\n", command);
        r[0] = cd.stat | 0x01; r[1] = 0x40;
        queue_response(ACK_DELAY, 5, r, 2);
        break;
    }
}

/* One sector passed under the head: route it to XA or to the data path. */
static void sector_event(void) {
    if (is_fast() && cd.sector_pending) {               /* the game is still busy with the one before */
        cd.next_sector = ps1_hw_now() + FAST_SECTOR;
        return;
    }
    uint8_t raw[RAW_SECTOR];
    if (!read_raw_sector(cd.read_lba, raw)) {
        printf("[CD] read past end of disc, lba=%u\n", cd.read_lba);
        stop_reading();
        queue_stat(0, 4);                                                /* INT4: data end */
        return;
    }
    cd.read_lba++;
    cd.next_sector += sector_cycles();
    cd.stat = STAT_MOTOR | STAT_READ;
    memcpy(cd.last_header, raw + 12, 8);

    /* Realtime audio sectors (submode & 0x44) go to the XA decoder when ADPCM
     * is on, or are dropped by the filter; neither case raises INT1. */
    if (raw[15] == 2 && (raw[18] & 0x44) == 0x44 && (cd.mode & 0x48)) {
        const bool wanted = !(cd.mode & 0x08) || (raw[16] == cd.filter_file && raw[17] == cd.filter_chan);
        if ((cd.mode & 0x40) && wanted && !cd.muted) ps1_xa_sector(raw);
        cd.xa++;
        return;
    }
    if (cd.sector_pending) cd.lost++;
    memcpy(cd.sector, raw, RAW_SECTOR);
    cd.sector_pending = true;
    cd.sector_due = ps1_hw_now();
}

/* The game acknowledges INT1 first and reads the sector afterwards. The console leaves it a
 * whole sector of time; with Fast Loading the next one, already there, would take its place:
 * CdRead found the wrong header and tried again, and what it left in memory was mixed up. */
static uint64_t sector_time(void) {
    return is_fast() && cd.unread_until > cd.sector_due ? cd.unread_until : cd.sector_due;
}

void ps1_cdrom_run(uint64_t now) {
    while (cd.reading && now >= cd.next_sector) sector_event();
    if (cd.irq_flag) return;                                             /* wait for the ack */
    if (cd.queued && now >= cd.queue[0].due) {
        response_t r = cd.queue[0];
        memmove(cd.queue, cd.queue + 1, sizeof(r) * (size_t)--cd.queued);
        raise_int(r.irq, r.data, r.len);
    } else if (!cd.queued && cd.sector_pending && now >= sector_time()) {
        memcpy(cd.data, cd.sector, RAW_SECTOR);
        cd.sector_pending = false;
        cd.delivered++;
        cd.unread_until = now + SECTOR_1X / 2;
        raise_int(1, &cd.stat, 1);
    }
}

uint64_t ps1_cdrom_next_event(void) {
    uint64_t t = cd.reading ? cd.next_sector : PS1_NO_EVENT;
    if (!cd.irq_flag) {
        if (cd.queued) { if (cd.queue[0].due < t) t = cd.queue[0].due; }
        else if (cd.sector_pending && sector_time() < t) t = sector_time();
    }
    return t;
}

static uint8_t fifo_byte(void) {
    if (cd.fifo_pos >= cd.fifo_end) return 0;
    if (cd.fifo_pos == 24 + USER_SECTOR - 1) cd.unread_until = 0;       /* what follows is error correction */
    return cd.data[cd.fifo_pos++];
}

uint32_t ps1_cdrom_dma_read(void) {
    uint32_t v = fifo_byte();
    v |= (uint32_t)fifo_byte() << 8;
    v |= (uint32_t)fifo_byte() << 16;
    v |= (uint32_t)fifo_byte() << 24;
    return v;
}

uint8_t ps1_cdrom_read_register(uint32_t reg) {
    switch (reg & 3) {
    case 0: {
        uint8_t s = cd.index;
        if (cd.param_count == 0) s |= 0x08;
        if (cd.param_count < 16) s |= 0x10;
        if (cd.resp_pos < cd.resp_len) s |= 0x20;
        if (cd.fifo_pos < cd.fifo_end) s |= 0x40;
        return s;
    }
    case 1: return cd.resp_pos < cd.resp_len ? cd.resp[cd.resp_pos++] : 0;
    case 2: return fifo_byte();
    default: return 0xE0 | ((cd.index & 1) ? cd.irq_flag : cd.irq_enable);
    }
}

void ps1_cdrom_write_register(uint32_t reg, uint8_t v) {
    reg &= 3;
    if (reg == 0) { cd.index = v & 3; return; }
    switch (reg << 4 | cd.index) {
    case 0x10: execute(v); break;
    case 0x20: if (cd.param_count < 16) cd.param[cd.param_count++] = v; break;
    case 0x21:
        cd.irq_enable = v & 0x1F;
        if (cd.irq_flag & cd.irq_enable) ps1_raise_interrupt(PS1_IRQ_CDROM);
        break;
    case 0x30:                                  /* HCHPCTL: BFRD loads the data FIFO */
        if (!(v & 0x80)) {
            cd.fifo_pos = cd.fifo_end = 0;
        } else if (cd.fifo_pos >= cd.fifo_end) {
            const bool whole = (cd.mode & 0x20) != 0;
            cd.fifo_pos = whole ? 12 : 24;
            cd.fifo_end = whole ? 12 + 2340 : 24 + 2048;
        }
        break;
    case 0x31:                                  /* HINTSTS: write 1 to acknowledge */
        if (cd.irq_flag && (v & cd.irq_flag)) {
            cd.irq_flag &= (uint8_t)~(v & 0x1F);
            if (!cd.irq_flag) {                 /* next INT cannot follow instantly */
                uint64_t soon = ps1_hw_now() + 1000;
                if (cd.queued && cd.queue[0].due < soon) cd.queue[0].due = soon;
                if (cd.sector_due < soon) cd.sector_due = soon;
            }
        }
        if (v & 0x40) cd.param_count = 0;
        break;
    case 0x22: cd.volume[0] = v; break;         /* CD audio volume: L to L, L to R, R to R, R to L */
    case 0x32: cd.volume[1] = v; break;
    case 0x13: cd.volume[2] = v; break;
    case 0x23: cd.volume[3] = v; break;
    case 0x33: if (v & 0x20) ps1_xa_set_volume(cd.volume); break;
    default: break;                             /* sound map */
    }
}

bool ps1_cdrom_init(void) {
    memset(&cd, 0, sizeof(cd));
    cd.stat = STAT_MOTOR;
    cd.volume[0] = cd.volume[2] = 0x80;
    cd.irq_enable = 0x1F;               /* as left by the BIOS boot sequence */
    return ensure_open();
}
