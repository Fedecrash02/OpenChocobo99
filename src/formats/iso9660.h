#ifndef ISO9660_H
#define ISO9660_H
/* Finds the files in the root folder of a disc image. Used by the drive of the port and
 * by the launcher, each with its own way to read a sector. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ISO_SECTOR 2048u

/* Reads the 2048 bytes of data of a sector. */
typedef bool (*iso_read_t)(void *user, uint32_t lba, uint8_t *data);

/* name: without the version, as in "SYSTEM.CNF". false if there is no such file. */
bool iso_find(iso_read_t read, void *user, const char *name, uint32_t *lba, uint32_t *size);

/* Sectors of the whole volume; 0 if this is not an ISO9660 disc. */
uint32_t iso_volume_sectors(iso_read_t read, void *user);

#ifdef __cplusplus
}
#endif
#endif
