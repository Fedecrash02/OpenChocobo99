#pragma once

#include "../core/types.h"

// PS1 CD-ROM emulation
// Reads game data from extracted ISO/filesystem instead of physical disc

typedef struct {
    const char* iso_path;
    const char* extracted_path;
    bool initialized;
} CdromDrive;

CrResult cdrom_init(CdromDrive* drive, const char* extracted_path);
void cdrom_shutdown(CdromDrive* drive);

// Read a sector from the CD
CrResult cdrom_read_sector(CdromDrive* drive, u32 sector, u8* buffer, u32 size);

// Read a file from the extracted filesystem
CrResult cdrom_read_file(CdromDrive* drive, const char* path, u8** out_data, size_t* out_size);

// Seek to a position
CrResult cdrom_seek(CdromDrive* drive, u32 sector);