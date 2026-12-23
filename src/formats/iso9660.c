#include "iso9660.h"
#include <string.h>

#define VOLUME_DESCRIPTOR 16u

static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool read_descriptor(iso_read_t read, void *user, uint8_t *sector) {
    return read(user, VOLUME_DESCRIPTOR, sector) && memcmp(sector, "\1CD001", 6) == 0;
}

uint32_t iso_volume_sectors(iso_read_t read, void *user) {
    uint8_t sector[ISO_SECTOR];
    return read_descriptor(read, user, sector) ? le32(sector + 80) : 0;
}

bool iso_find(iso_read_t read, void *user, const char *name, uint32_t *lba, uint32_t *size) {
    uint8_t sector[ISO_SECTOR];
    if (!read_descriptor(read, user, sector)) return false;
    const uint32_t folder = le32(sector + 156 + 2), sectors = le32(sector + 156 + 10) / ISO_SECTOR;
    const size_t length = strlen(name);

    for (uint32_t i = 0; i < sectors; i++) {
        if (!read(user, folder + i, sector)) return false;
        /* Entries never cross a sector: a length of 0 means that the rest is empty. */
        for (uint32_t at = 0; at + 33 < ISO_SECTOR && sector[at]; at += sector[at]) {
            const uint8_t *entry = sector + at;
            const uint32_t n = entry[32];
            if (at + 33 + n > ISO_SECTOR || n < length || memcmp(entry + 33, name, length) != 0) continue;
            if (n != length && entry[33 + length] != ';') continue;
            *lba = le32(entry + 2);
            *size = le32(entry + 10);
            return true;
        }
    }
    return false;
}
