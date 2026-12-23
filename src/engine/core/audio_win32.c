// Audio output through waveOut: 44100 Hz, 16-bit stereo, a pool of blocks that
// are recycled as the driver finishes with them.
#include "platform.h"
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCKS 32
#define BLOCK_FRAMES 1024

static HWAVEOUT g_out = NULL;
static WAVEHDR g_block[BLOCKS];
static s16 g_data[BLOCKS][BLOCK_FRAMES * 2];
static u32 g_next = 0;
static u32 g_written = 0;           // frames handed to the driver, wraps like its position
static bool g_failed = false;
static u32 g_underruns = 0, g_dropped = 0;

static void close_output(void) {
    if (!g_out) return;
    waveOutReset(g_out);            // returns every block, so none is left pending
    for (int i = 0; i < BLOCKS; i++) waveOutUnprepareHeader(g_out, &g_block[i], sizeof(WAVEHDR));
    waveOutClose(g_out);
    g_out = NULL;
    printf("[AUDIO] closed: underruns=%u dropped=%u\n", g_underruns, g_dropped);
}

static bool open_output(void) {
    if (g_out) return true;
    if (g_failed) return false;
    WAVEFORMATEX f = {0};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 2;
    f.nSamplesPerSec = 44100;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 4;
    f.nAvgBytesPerSec = 44100 * 4;
    const MMRESULT r = waveOutOpen(&g_out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        printf("[AUDIO] no output device (waveOutOpen error %u), running silent\n", (unsigned)r);
        g_out = NULL;
        g_failed = true;
        return false;
    }
    for (int i = 0; i < BLOCKS; i++) {
        g_block[i].lpData = (LPSTR)g_data[i];
        g_block[i].dwBufferLength = sizeof(g_data[i]);
        waveOutPrepareHeader(g_out, &g_block[i], sizeof(WAVEHDR));
    }
    atexit(close_output);
    printf("[AUDIO] waveOut 44100 Hz stereo\n");
    return true;
}

static s32 frames_queued(void) {
    MMTIME t = { .wType = TIME_SAMPLES };
    if (waveOutGetPosition(g_out, &t, sizeof(t)) != MMSYSERR_NOERROR) return 0;
    const u32 played = t.wType == TIME_BYTES ? t.u.cb / 4 : t.u.sample;
    const s32 q = (s32)(g_written - played);
    return q < 0 ? 0 : q;
}

static void submit(const s16* frames, u32 count) {
    while (count) {
        WAVEHDR* h = &g_block[g_next];
        const u32 n = count < BLOCK_FRAMES ? count : BLOCK_FRAMES;
        if (h->dwFlags & WHDR_INQUEUE) { g_dropped += count; return; }
        if (frames) memcpy(h->lpData, frames, n * 4);
        else memset(h->lpData, 0, n * 4);
        h->dwBufferLength = n * 4;
        if (waveOutWrite(g_out, h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) { g_dropped += count; return; }
        g_next = (g_next + 1) % BLOCKS;
        g_written += n;
        count -= n;
        if (frames) frames += n * 2;
    }
}

s32 platform_audio_queued(void) { return open_output() ? frames_queued() : -1; }

void platform_audio_write(const s16* frames, u32 count) {
    if (!open_output()) return;
    // Empty queue: start, or start again after a stall, with the full latency
    if (frames_queued() == 0) {
        if (g_written) g_underruns++;
        submit(NULL, PLATFORM_AUDIO_TARGET);
    }
    submit(frames, count);
}
