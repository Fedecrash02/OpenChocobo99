#pragma once

#include "../core/types.h"

// PS1 SPU audio emulation
// VAG ADPCM decoding and playback via miniaudio

typedef struct {
    u8* vag_data;
    size_t vag_size;
    bool looping;
    bool playing;
} SpuChannel;

CrResult spu_init(void);
void spu_shutdown(void);
void spu_update(void);

// Load a VAG ADPCM sound
CrResult spu_load_vag(SpuChannel* channel, const char* path);

// Play a channel
void spu_play(SpuChannel* channel);

// Stop a channel
void spu_stop(SpuChannel* channel);

// Set volume (0-127)
void spu_set_volume(SpuChannel* channel, u8 volume);