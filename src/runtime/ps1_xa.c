/* XA ADPCM: the audio sectors interleaved with the FMV streams. The CD-ROM
 * controller decodes them and feeds the SPU, resampling 37800 Hz (or 18900 Hz,
 * played twice) to 44100 Hz with a 7/6 polyphase filter. */

#include "ps1_hw.h"
#include <string.h>

#define RING 32u

static struct {
    int32_t  s1[2], s2[2];              /* ADPCM history, per channel */
    int16_t  ring[2][RING];
    uint32_t pos, six;
    uint8_t  vol[4];                    /* L->L, L->R, R->R, R->L; 0x80 = unity */
} xa = { .vol = { 0x80, 0, 0x80, 0 }, .six = 6 };

static const int16_t k_zigzag[7][29] = {
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, -0x0002, 0x000A, -0x0022, 0x0041, -0x0054,
      0x0034, 0x0009, -0x010A, 0x0400, -0x0A78, 0x234C, 0x6794, -0x1780, 0x0BCD, -0x0623,
      0x0350, -0x016D, 0x006B, 0x000A, -0x0010, 0x0011, -0x0008, 0x0003, -0x0001 },
    { 0x0000, 0x0000, 0x0000, -0x0002, 0x0000, 0x0003, -0x0013, 0x003C, -0x004B, 0x00A2,
      -0x00E3, 0x0132, -0x0043, -0x0267, 0x0C9D, 0x74BB, -0x11B4, 0x09B8, -0x05BF, 0x0372,
      -0x01A8, 0x00A6, -0x001B, 0x0005, 0x0006, -0x0008, 0x0003, -0x0001, 0x0000 },
    { 0x0000, 0x0000, -0x0001, 0x0003, -0x0002, -0x0005, 0x001F, -0x004A, 0x00B3, -0x0192,
      0x02B1, -0x039E, 0x04F8, -0x05A6, 0x7939, -0x05A6, 0x04F8, -0x039E, 0x02B1, -0x0192,
      0x00B3, -0x004A, 0x001F, -0x0005, -0x0002, 0x0003, -0x0001, 0x0000, 0x0000 },
    { 0x0000, -0x0001, 0x0003, -0x0008, 0x0006, 0x0005, -0x001B, 0x00A6, -0x01A8, 0x0372,
      -0x05BF, 0x09B8, -0x11B4, 0x74BB, 0x0C9D, -0x0267, -0x0043, 0x0132, -0x00E3, 0x00A2,
      -0x004B, 0x003C, -0x0013, 0x0003, 0x0000, -0x0002, 0x0000, 0x0000, 0x0000 },
    { -0x0001, 0x0003, -0x0008, 0x0011, -0x0010, 0x000A, 0x006B, -0x016D, 0x0350, -0x0623,
      0x0BCD, -0x1780, 0x6794, 0x234C, -0x0A78, 0x0400, -0x010A, 0x0009, 0x0034, -0x0054,
      0x0041, -0x0022, 0x000A, -0x0001, 0x0000, 0x0001, 0x0000, 0x0000, 0x0000 },
    { 0x0002, -0x0008, 0x0010, -0x0023, 0x002B, 0x001A, -0x00EB, 0x027B, -0x0548, 0x0AFA,
      -0x16FA, 0x53E0, 0x3C07, -0x1249, 0x080E, -0x0347, 0x015B, -0x0044, -0x0017, 0x0046,
      -0x0023, 0x0011, -0x0005, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { -0x0005, 0x0011, -0x0023, 0x0046, -0x0017, -0x0044, 0x015B, -0x0347, 0x080E, -0x1249,
      0x3C07, 0x53E0, -0x16FA, 0x0AFA, -0x0548, 0x027B, -0x00EB, 0x001A, 0x002B, -0x0023,
      0x0010, -0x0008, 0x0002, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 }
};

static inline int32_t clamp16(int32_t v) { return v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v; }

void ps1_xa_reset(void) {
    memset(xa.s1, 0, sizeof(xa.s1));
    memset(xa.s2, 0, sizeof(xa.s2));
    memset(xa.ring, 0, sizeof(xa.ring));
}

void ps1_xa_set_volume(const uint8_t vol[4]) { memcpy(xa.vol, vol, 4); }

static int32_t interpolate(const int16_t *ring, const int16_t *table) {
    int32_t sum = 0;
    for (uint32_t i = 0; i < 29u; i++) sum += ring[(xa.pos - 1u - i) & (RING - 1u)] * table[i] / 0x8000;
    return clamp16(sum);
}

static void push_37800(int16_t left, int16_t right) {
    xa.ring[0][xa.pos & (RING - 1u)] = left;
    xa.ring[1][xa.pos & (RING - 1u)] = right;
    xa.pos++;
    if (--xa.six) return;
    xa.six = 6;
    for (int t = 0; t < 7; t++) {
        const int32_t l = interpolate(xa.ring[0], k_zigzag[t]), r = interpolate(xa.ring[1], k_zigzag[t]);
        ps1_spu_push_cd((int16_t)clamp16((l * xa.vol[0] + r * xa.vol[3]) >> 7),
                        (int16_t)clamp16((l * xa.vol[1] + r * xa.vol[2]) >> 7));
    }
}

/* One of the 4 (8-bit) or 8 (4-bit) sound units of a 128-byte group. */
static void decode_unit(const uint8_t *group, uint32_t unit, bool wide, uint32_t ch, int16_t out[28]) {
    static const int32_t pos[4] = { 0, 60, 115, 98 }, neg[4] = { 0, 0, -52, -55 };
    const uint8_t param = group[4u + unit];
    const uint32_t filter = (param >> 4) & 3u, limit = wide ? 8u : 12u;
    const uint32_t shift = (param & 15u) > limit ? 9u : param & 15u;
    for (uint32_t i = 0; i < 28u; i++) {
        const uint8_t *word = group + 16u + i * 4u;
        const uint32_t raw = wide ? (uint32_t)word[unit] << 8
                                  : (uint32_t)(word[unit >> 1] >> ((unit & 1u) * 4u) & 15u) << 12;
        int32_t s = (int16_t)raw >> shift;
        s = clamp16(s + ((xa.s1[ch] * pos[filter] + xa.s2[ch] * neg[filter] + 32) >> 6));
        xa.s2[ch] = xa.s1[ch];
        xa.s1[ch] = s;
        out[i] = (int16_t)s;
    }
}

void ps1_xa_sector(const uint8_t *raw) {
    const uint8_t coding = raw[19];
    const bool stereo = coding & 0x01, half_rate = coding & 0x04, wide = coding & 0x10;
    const uint32_t units = wide ? 4u : 8u;
    ps1_spu_run(ps1_hw_now());
    for (uint32_t g = 0; g < 18u; g++) {
        const uint8_t *group = raw + 24u + g * 128u;
        for (uint32_t u = 0; u < units; u += stereo ? 2u : 1u) {
            int16_t pcm[2][28];
            decode_unit(group, u, wide, 0, pcm[0]);
            if (stereo) decode_unit(group, u + 1u, wide, 1, pcm[1]);
            const int16_t *right = pcm[stereo ? 1 : 0];
            for (uint32_t i = 0; i < 28u; i++)
                for (int rep = half_rate ? 2 : 1; rep; rep--) push_37800(pcm[0][i], right[i]);
        }
    }
}
