#include "spu.h"
#include "../core/core.h"
#include <stdio.h>

CrResult spu_init(void) {
    CR_LOG(CR_LOG_INFO, "SPU initialized");
    return CR_OK;
}

void spu_shutdown(void) {
    CR_LOG(CR_LOG_INFO, "SPU shutdown");
}

void spu_update(void) {
    // Process audio queue
}

CrResult spu_load_vag(SpuChannel* channel, const char* path) {
    if (!channel || !path) return CR_ERR_INVALID_ARG;
    (void)path;
    CR_LOG(CR_LOG_WARN, "spu_load_vag not implemented");
    return CR_ERR_UNSUPPORTED;
}

void spu_play(SpuChannel* channel) {
    if (!channel) return;
    channel->playing = true;
}

void spu_stop(SpuChannel* channel) {
    if (!channel) return;
    channel->playing = false;
}

void spu_set_volume(SpuChannel* channel, u8 volume) {
    if (!channel) return;
    (void)volume;
}