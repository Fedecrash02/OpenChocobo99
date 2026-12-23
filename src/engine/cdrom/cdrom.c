#include "cdrom.h"
#include "../core/core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

CrResult cdrom_init(CdromDrive* drive, const char* extracted_path) {
    if (!drive) return CR_ERR_INVALID_ARG;
    
    memset(drive, 0, sizeof(*drive));
    drive->extracted_path = extracted_path;
    drive->initialized = true;
    
    CR_LOG(CR_LOG_INFO, "CD-ROM initialized (extracted path: %s)", extracted_path ? extracted_path : "(none)");
    return CR_OK;
}

void cdrom_shutdown(CdromDrive* drive) {
    if (!drive) return;
    drive->initialized = false;
    CR_LOG(CR_LOG_INFO, "CD-ROM shutdown");
}

CrResult cdrom_read_sector(CdromDrive* drive, u32 sector, u8* buffer, u32 size) {
    if (!drive || !buffer) return CR_ERR_INVALID_ARG;
    (void)sector; (void)size;
    CR_LOG(CR_LOG_WARN, "cdrom_read_sector not implemented");
    return CR_ERR_UNSUPPORTED;
}

CrResult cdrom_read_file(CdromDrive* drive, const char* path, u8** out_data, size_t* out_size) {
    if (!drive || !path || !out_data || !out_size) return CR_ERR_INVALID_ARG;
    
    char full_path[1024];
    snprintf(full_path, sizeof(full_path), "%s/%s", drive->extracted_path ? drive->extracted_path : ".", path);
    
    FILE* f = fopen(full_path, "rb");
    if (!f) {
        CR_LOG(CR_LOG_WARN, "Failed to open file: %s", full_path);
        return CR_ERR_NOT_FOUND;
    }
    
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    
    u8* data = (u8*)mem_arena_alloc(mem_asset_arena(), file_size, 16);
    if (!data) {
        fclose(f);
        return CR_ERR_OOM;
    }
    
    fread(data, 1, file_size, f);
    fclose(f);
    
    *out_data = data;
    *out_size = (size_t)file_size;
    return CR_OK;
}

CrResult cdrom_seek(CdromDrive* drive, u32 sector) {
    if (!drive) return CR_ERR_INVALID_ARG;
    (void)sector;
    return CR_OK;
}