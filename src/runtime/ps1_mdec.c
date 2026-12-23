/* PS1 MDEC (macroblock decoder): 0x1F801820 / 0x1F801824.
 *
 * Input is consumed one halfword at a time by a run-length state machine, so
 * DMA0 can be stalled and resumed at any word boundary exactly as on hardware:
 * no input is accepted while a decoded macroblock is waiting in the output. */
#include "ps1_hw.h"
#include <string.h>

enum { CMD_NONE, CMD_DECODE, CMD_QUANT, CMD_SCALE, CMD_IGNORE };

static const uint8_t k_zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static struct {
    int      cmd;
    uint32_t remaining;         /* parameter words still expected */
    uint32_t param_index;
    bool     enable_in, enable_out;
    uint8_t  depth;             /* 0=4bit 1=8bit 2=24bit 3=15bit */
    bool     out_signed, out_bit15;

    uint8_t  quant[2][64];      /* 0=luma 1=chroma, in zigzag order */
    int16_t  scale[64];

    int      block;             /* 0=Cr 1=Cb 2..5=Y1..Y4 (colour modes) */
    int      coeff;             /* -1: waiting for the DC word */
    int      qscale;
    int16_t  coeffs[64];
    int16_t  pixels[6][64];

    uint32_t out[192];
    uint32_t out_count, out_pos;
    uint32_t macroblocks;
} m = { .block = 0, .coeff = -1 };

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int sext10(uint32_t v) { return (int)((v & 0x3FF) ^ 0x200) - 0x200; }

static void reset_decoder(void) {
    m.block = 0;
    m.coeff = -1;
    memset(m.coeffs, 0, sizeof(m.coeffs));
}

static void idct(const int16_t *in, int16_t *out) {
    int32_t a[64], b[64];
    for (int i = 0; i < 64; i++) a[i] = in[i];
    int32_t *src = a, *dst = b;
    for (int pass = 0; pass < 2; pass++) {
        for (int x = 0; x < 8; x++) {
            for (int y = 0; y < 8; y++) {
                int64_t sum = 0;
                for (int z = 0; z < 8; z++)
                    sum += (int64_t)src[y + z * 8] * (m.scale[x + z * 8] / 8);
                dst[x + y * 8] = (int32_t)((sum + 0xFFF) >> 13);
            }
        }
        int32_t *t = src; src = dst; dst = t;
    }
    for (int i = 0; i < 64; i++) out[i] = (int16_t)clampi(src[i], -128, 127);
}

static void put_byte(uint32_t index, uint8_t v) {
    m.out[index >> 2] |= (uint32_t)v << ((index & 3) * 8);
}

static void emit_macroblock(void) {
    const int flip = m.out_signed ? 0 : 0x80;
    memset(m.out, 0, sizeof(m.out));
    m.out_pos = 0;

    if (m.depth < 2) {                          /* monochrome 8x8 */
        for (int i = 0; i < 64; i++) {
            uint8_t y = (uint8_t)(m.pixels[0][i] ^ flip);
            if (m.depth == 1) put_byte((uint32_t)i, y);
            else m.out[i >> 3] |= (uint32_t)(y >> 4) << ((i & 7) * 4);
        }
        m.out_count = m.depth == 1 ? 16 : 8;
    } else {                                    /* colour 16x16 */
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                int cr = m.pixels[0][(x >> 1) + (y >> 1) * 8];
                int cb = m.pixels[1][(x >> 1) + (y >> 1) * 8];
                int lum = m.pixels[2 + (x >> 3) + (y >> 3) * 2][(x & 7) + (y & 7) * 8];
                int r = clampi(lum + ((1436 * cr) >> 10), -128, 127) ^ flip;
                int g = clampi(lum - ((352 * cb + 731 * cr) >> 10), -128, 127) ^ flip;
                int b = clampi(lum + ((1815 * cb) >> 10), -128, 127) ^ flip;
                uint32_t i = (uint32_t)(x + y * 16);
                if (m.depth == 2) {
                    put_byte(i * 3 + 0, (uint8_t)r);
                    put_byte(i * 3 + 1, (uint8_t)g);
                    put_byte(i * 3 + 2, (uint8_t)b);
                } else {
                    uint32_t p = ((uint32_t)(r & 0xFF) >> 3) | (((uint32_t)(g & 0xFF) >> 3) << 5) |
                                 (((uint32_t)(b & 0xFF) >> 3) << 10) | (m.out_bit15 ? 0x8000u : 0u);
                    m.out[i >> 1] |= p << ((i & 1) * 16);
                }
            }
        }
        m.out_count = m.depth == 2 ? 192 : 128;
    }
    m.macroblocks++;
}

static void finish_block(void) {
    idct(m.coeffs, m.pixels[m.block]);
    memset(m.coeffs, 0, sizeof(m.coeffs));
    m.coeff = -1;
    if (++m.block == (m.depth < 2 ? 1 : 6)) {
        m.block = 0;
        emit_macroblock();
    }
}

static void decode_halfword(uint16_t h) {
    const uint8_t *qt = m.quant[(m.depth >= 2 && m.block < 2) ? 1 : 0];
    if (m.coeff < 0) {
        if (h == 0xFE00) return;                /* padding between blocks */
        m.qscale = h >> 10;
        int v = m.qscale ? sext10(h) * qt[0] : sext10(h) * 2;
        m.coeffs[0] = (int16_t)clampi(v, -0x400, 0x3FF);
        m.coeff = 0;
        return;
    }
    m.coeff += (h >> 10) + 1;
    if (m.coeff <= 63) {
        if (m.qscale)
            m.coeffs[k_zigzag[m.coeff]] =
                (int16_t)clampi((sext10(h) * qt[m.coeff] * m.qscale + 4) >> 3, -0x400, 0x3FF);
        else
            m.coeffs[m.coeff] = (int16_t)clampi(sext10(h) * 2, -0x400, 0x3FF);
    }
    if (m.coeff >= 63) finish_block();
}

void ps1_mdec_write_data(uint32_t v) {
    if (m.cmd == CMD_NONE) {
        m.param_index = 0;
        m.depth = (v >> 27) & 3;
        m.out_signed = (v >> 26) & 1;
        m.out_bit15 = (v >> 25) & 1;
        switch (v >> 29) {
        case 1: m.cmd = CMD_DECODE; m.remaining = v & 0xFFFF; reset_decoder(); break;
        case 2: m.cmd = CMD_QUANT;  m.remaining = (v & 1) ? 32 : 16; break;
        case 3: m.cmd = CMD_SCALE;  m.remaining = 32; break;
        default: m.cmd = CMD_IGNORE; m.remaining = v & 0xFFFF; break;
        }
        if (m.remaining == 0) m.cmd = CMD_NONE;
        return;
    }

    if (m.cmd == CMD_DECODE) {
        decode_halfword((uint16_t)v);
        decode_halfword((uint16_t)(v >> 16));
    } else if (m.cmd == CMD_QUANT) {
        for (int i = 0; i < 4; i++)
            ((uint8_t *)m.quant)[m.param_index * 4 + (uint32_t)i] = (uint8_t)(v >> (i * 8));
    } else if (m.cmd == CMD_SCALE) {
        m.scale[m.param_index * 2] = (int16_t)v;
        m.scale[m.param_index * 2 + 1] = (int16_t)(v >> 16);
    }
    m.param_index++;
    if (--m.remaining == 0) m.cmd = CMD_NONE;
}

void ps1_mdec_write_control(uint32_t v) {
    if (v & 0x80000000u) {                      /* abort command, flush FIFOs */
        m.cmd = CMD_NONE;
        m.remaining = 0;
        m.out_count = m.out_pos = 0;
        m.depth = 0;
        m.out_signed = m.out_bit15 = false;
        reset_decoder();
    }
    m.enable_in = (v >> 30) & 1;
    m.enable_out = (v >> 29) & 1;
}

bool ps1_mdec_input_ready(void) { return m.out_pos == m.out_count; }
uint32_t ps1_mdec_output_words(void) { return m.out_count - m.out_pos; }
uint32_t ps1_mdec_macroblocks(void) { return m.macroblocks; }

uint32_t ps1_mdec_read_data(void) {
    return m.out_pos < m.out_count ? m.out[m.out_pos++] : 0;
}

uint32_t ps1_mdec_read_status(void) {
    const bool out_ready = m.out_pos < m.out_count;
    uint32_t s = (m.remaining - 1) & 0xFFFF;
    if (m.cmd == CMD_NONE) s = 0xFFFF;
    s |= (uint32_t)((m.block + 4) % 6) << 16;   /* Y1..Y4=0..3 Cr=4 Cb=5 */
    s |= (uint32_t)m.out_bit15 << 23 | (uint32_t)m.out_signed << 24 | (uint32_t)m.depth << 25;
    if (m.enable_out && out_ready) s |= 1u << 27;
    if (m.enable_in && !out_ready) s |= 1u << 28;
    if (m.cmd != CMD_NONE || out_ready) s |= 1u << 29;
    if (out_ready) s |= 1u << 30;
    else s |= 1u << 31;
    return s;
}
