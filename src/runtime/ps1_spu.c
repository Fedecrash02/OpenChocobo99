/* SPU: 24 ADPCM voices with ADSR, noise, pitch modulation and reverb, plus the
 * CD audio input. One output sample every 768 CPU cycles (44100 Hz).
 *
 * The SPU is brought up to date lazily: before any register or DMA access that
 * can change the sound, when XA audio arrives, and at every VBlank, when the
 * finished samples are handed to the host. */

#include "ps1_hw.h"
#include "../engine/core/platform.h"
#include <string.h>

#define CYCLES_PER_SAMPLE 768u
#define RAM_SIZE 0x80000u
#define VOICES 24
#define BLOCK_SAMPLES 28

/* Register offsets from 0x1F801C00 */
#define R_MVOL    0x180u
#define R_EVOL    0x184u
#define R_KON     0x188u
#define R_KOFF    0x18Cu
#define R_PMON    0x190u
#define R_NON     0x194u
#define R_EON     0x198u
#define R_ENDX    0x19Cu
#define R_ESA     0x1A2u                /* reverb work area start */
#define R_IRQA    0x1A4u
#define R_TSA     0x1A6u
#define R_DATA    0x1A8u
#define R_CNT     0x1AAu
#define R_STAT    0x1AEu
#define R_CDVOL   0x1B0u
#define R_MVOLX   0x1B8u
#define R_REVERB  0x1C0u
#define R_VOLX    0x200u

#define CNT_ENABLE      0x8000u
#define CNT_UNMUTE      0x4000u
#define CNT_REVERB      0x0080u
#define CNT_IRQ         0x0040u
#define CNT_CD_REVERB   0x0004u
#define CNT_CD          0x0001u

typedef enum { ENV_OFF, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE } phase_t;

typedef struct { int32_t level; uint32_t counter; } envelope_t;

typedef struct {
    uint32_t addr, repeat;              /* byte addresses in sound RAM */
    bool     repeat_fixed;              /* repeat address written by the CPU after key on */
    uint8_t  flags;                     /* of the block being played */
    uint32_t pos;                       /* 20.12 position in the block */
    int16_t  pcm[3 + BLOCK_SAMPLES];    /* last 3 samples of the previous block first */
    phase_t  phase;
    envelope_t env, vol[2];
    int32_t  out;                       /* after ADSR */
} voice_t;

static uint8_t  ram[RAM_SIZE];
static uint16_t regs[0x200];            /* last value written, by halfword */

static struct {
    voice_t  voice[VOICES];
    envelope_t mvol[2];
    uint64_t last;                      /* guest time of the last sample */
    uint32_t transfer, capture, endx;
    bool     irq;
    int32_t  noise, noise_timer;

    uint32_t rev_addr;                  /* byte address of the reverb cursor */
    int32_t  rev_in[2][64], rev_out[2][64];
    uint32_t rev_pos;

    int16_t  cd[1u << 14][2];           /* CD audio waiting to be mixed */
    uint32_t cd_read, cd_write, cd_delay;

    int16_t  out[4096][2];              /* samples made since the last VBlank */
    uint32_t out_count;
} spu;

static const int16_t k_gauss[512] = {
    -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001,
    -0x0001, -0x0001, -0x0001, -0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0001,
    0x0001, 0x0001, 0x0001, 0x0002, 0x0002, 0x0002, 0x0003, 0x0003, 0x0003, 0x0004, 0x0004, 0x0005,
    0x0005, 0x0006, 0x0007, 0x0007, 0x0008, 0x0009, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E,
    0x000F, 0x0010, 0x0011, 0x0012, 0x0013, 0x0015, 0x0016, 0x0018, 0x0019, 0x001B, 0x001C, 0x001E,
    0x0020, 0x0021, 0x0023, 0x0025, 0x0027, 0x0029, 0x002C, 0x002E, 0x0030, 0x0033, 0x0035, 0x0038,
    0x003A, 0x003D, 0x0040, 0x0043, 0x0046, 0x0049, 0x004D, 0x0050, 0x0054, 0x0057, 0x005B, 0x005F,
    0x0063, 0x0067, 0x006B, 0x006F, 0x0074, 0x0078, 0x007D, 0x0082, 0x0087, 0x008C, 0x0091, 0x0096,
    0x009C, 0x00A1, 0x00A7, 0x00AD, 0x00B3, 0x00BA, 0x00C0, 0x00C7, 0x00CD, 0x00D4, 0x00DB, 0x00E3,
    0x00EA, 0x00F2, 0x00FA, 0x0101, 0x010A, 0x0112, 0x011B, 0x0123, 0x012C, 0x0135, 0x013F, 0x0148,
    0x0152, 0x015C, 0x0166, 0x0171, 0x017B, 0x0186, 0x0191, 0x019C, 0x01A8, 0x01B4, 0x01C0, 0x01CC,
    0x01D9, 0x01E5, 0x01F2, 0x0200, 0x020D, 0x021B, 0x0229, 0x0237, 0x0246, 0x0255, 0x0264, 0x0273,
    0x0283, 0x0293, 0x02A3, 0x02B4, 0x02C4, 0x02D6, 0x02E7, 0x02F9, 0x030B, 0x031D, 0x0330, 0x0343,
    0x0356, 0x036A, 0x037E, 0x0392, 0x03A7, 0x03BC, 0x03D1, 0x03E7, 0x03FC, 0x0413, 0x042A, 0x0441,
    0x0458, 0x0470, 0x0488, 0x04A0, 0x04B9, 0x04D2, 0x04EC, 0x0506, 0x0520, 0x053B, 0x0556, 0x0572,
    0x058E, 0x05AA, 0x05C7, 0x05E4, 0x0601, 0x061F, 0x063E, 0x065C, 0x067C, 0x069B, 0x06BB, 0x06DC,
    0x06FD, 0x071E, 0x0740, 0x0762, 0x0784, 0x07A7, 0x07CB, 0x07EF, 0x0813, 0x0838, 0x085D, 0x0883,
    0x08A9, 0x08D0, 0x08F7, 0x091E, 0x0946, 0x096F, 0x0998, 0x09C1, 0x09EB, 0x0A16, 0x0A40, 0x0A6C,
    0x0A98, 0x0AC4, 0x0AF1, 0x0B1E, 0x0B4C, 0x0B7A, 0x0BA9, 0x0BD8, 0x0C07, 0x0C38, 0x0C68, 0x0C99,
    0x0CCB, 0x0CFD, 0x0D30, 0x0D63, 0x0D97, 0x0DCB, 0x0E00, 0x0E35, 0x0E6B, 0x0EA1, 0x0ED7, 0x0F0F,
    0x0F46, 0x0F7F, 0x0FB7, 0x0FF1, 0x102A, 0x1065, 0x109F, 0x10DB, 0x1116, 0x1153, 0x118F, 0x11CD,
    0x120B, 0x1249, 0x1288, 0x12C7, 0x1307, 0x1347, 0x1388, 0x13C9, 0x140B, 0x144D, 0x1490, 0x14D4,
    0x1517, 0x155C, 0x15A0, 0x15E6, 0x162C, 0x1672, 0x16B9, 0x1700, 0x1747, 0x1790, 0x17D8, 0x1821,
    0x186B, 0x18B5, 0x1900, 0x194B, 0x1996, 0x19E2, 0x1A2E, 0x1A7B, 0x1AC8, 0x1B16, 0x1B64, 0x1BB3,
    0x1C02, 0x1C51, 0x1CA1, 0x1CF1, 0x1D42, 0x1D93, 0x1DE5, 0x1E37, 0x1E89, 0x1EDC, 0x1F2F, 0x1F82,
    0x1FD6, 0x202A, 0x207F, 0x20D4, 0x2129, 0x217F, 0x21D5, 0x222C, 0x2282, 0x22DA, 0x2331, 0x2389,
    0x23E1, 0x2439, 0x2492, 0x24EB, 0x2545, 0x259E, 0x25F8, 0x2653, 0x26AD, 0x2708, 0x2763, 0x27BE,
    0x281A, 0x2876, 0x28D2, 0x292E, 0x298B, 0x29E7, 0x2A44, 0x2AA1, 0x2AFF, 0x2B5C, 0x2BBA, 0x2C18,
    0x2C76, 0x2CD4, 0x2D33, 0x2D91, 0x2DF0, 0x2E4F, 0x2EAE, 0x2F0D, 0x2F6C, 0x2FCC, 0x302B, 0x308B,
    0x30EA, 0x314A, 0x31AA, 0x3209, 0x3269, 0x32C9, 0x3329, 0x3389, 0x33E9, 0x3449, 0x34A9, 0x3509,
    0x3569, 0x35C9, 0x3629, 0x3689, 0x36E8, 0x3748, 0x37A8, 0x3807, 0x3867, 0x38C6, 0x3926, 0x3985,
    0x39E4, 0x3A43, 0x3AA2, 0x3B00, 0x3B5F, 0x3BBD, 0x3C1B, 0x3C79, 0x3CD7, 0x3D35, 0x3D92, 0x3DEF,
    0x3E4C, 0x3EA9, 0x3F05, 0x3F62, 0x3FBD, 0x4019, 0x4074, 0x40D0, 0x412A, 0x4185, 0x41DF, 0x4239,
    0x4292, 0x42EB, 0x4344, 0x439C, 0x43F4, 0x444C, 0x44A3, 0x44FA, 0x4550, 0x45A6, 0x45FC, 0x4651,
    0x46A6, 0x46FA, 0x474E, 0x47A1, 0x47F4, 0x4846, 0x4898, 0x48E9, 0x493A, 0x498A, 0x49D9, 0x4A29,
    0x4A77, 0x4AC5, 0x4B13, 0x4B5F, 0x4BAC, 0x4BF7, 0x4C42, 0x4C8D, 0x4CD7, 0x4D20, 0x4D68, 0x4DB0,
    0x4DF7, 0x4E3E, 0x4E84, 0x4EC9, 0x4F0E, 0x4F52, 0x4F95, 0x4FD7, 0x5019, 0x505A, 0x509A, 0x50DA,
    0x5118, 0x5156, 0x5194, 0x51D0, 0x520C, 0x5247, 0x5281, 0x52BA, 0x52F3, 0x532A, 0x5361, 0x5397,
    0x53CC, 0x5401, 0x5434, 0x5467, 0x5499, 0x54CA, 0x54FA, 0x5529, 0x5558, 0x5585, 0x55B2, 0x55DE,
    0x5609, 0x5632, 0x565B, 0x5684, 0x56AB, 0x56D1, 0x56F6, 0x571B, 0x573E, 0x5761, 0x5782, 0x57A3,
    0x57C3, 0x57E2, 0x57FF, 0x581C, 0x5838, 0x5853, 0x586D, 0x5886, 0x589E, 0x58B5, 0x58CB, 0x58E0,
    0x58F4, 0x5907, 0x5919, 0x592A, 0x593A, 0x5949, 0x5958, 0x5965, 0x5971, 0x597C, 0x5986, 0x598F,
    0x5997, 0x599E, 0x59A4, 0x59A9, 0x59AD, 0x59B0, 0x59B2, 0x59B3
};

static const int16_t k_reverb_fir[39] = {
    -0x0001, 0, 0x0002, 0, -0x000A, 0, 0x0023, 0, -0x0067, 0, 0x010A, 0, -0x0268, 0, 0x0534, 0,
    -0x0B90, 0, 0x2806, 0x4000, 0x2806, 0, -0x0B90, 0, 0x0534, 0, -0x0268, 0, 0x010A, 0, -0x0067, 0,
    0x0023, 0, -0x000A, 0, 0x0002, 0, -0x0001
};

static inline uint16_t reg(uint32_t off) { return regs[off >> 1]; }
static inline uint32_t reg32(uint32_t off) { return reg(off) | (uint32_t)reg(off + 2) << 16; }
static inline int32_t clamp16(int32_t v) { return v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v; }

static inline int16_t ram_get(uint32_t a) { a &= RAM_SIZE - 2u; return (int16_t)(ram[a] | ram[a + 1] << 8); }
static inline void ram_set(uint32_t a, uint32_t v) {
    a &= RAM_SIZE - 2u;
    ram[a] = (uint8_t)v;
    ram[a + 1] = (uint8_t)(v >> 8);
}

/* The CPU can ask for an interrupt when a sound RAM address is accessed. */
static void check_irq(uint32_t addr, uint32_t size) {
    if ((reg(R_CNT) & (CNT_ENABLE | CNT_IRQ)) != (CNT_ENABLE | CNT_IRQ) || spu.irq) return;
    const uint32_t a = reg(R_IRQA) * 8u;
    if (a >= addr && a < addr + size) { spu.irq = true; ps1_raise_interrupt(PS1_IRQ_SPU); }
}

/* ------------------------------------------------------------- envelopes -- */

/* rate: bits 6-2 shift, bits 1-0 step. Shared by ADSR and volume sweeps. */
static void envelope_step(envelope_t *e, uint32_t rate, uint32_t never, bool exponential, bool decrease,
                          bool negative) {
    const uint32_t shift = rate >> 2;
    int32_t  step = 7 - (int32_t)(rate & 3u);
    uint32_t inc = shift > 11u ? 0x8000u >> (shift - 11u) : 0x8000u;
    if (decrease != negative) step = ~step;
    if (shift < 11u) step *= 1 << (11u - shift);
    if (exponential) {
        if (decrease) {
            step = (step * (e->level < 0 ? -e->level : e->level)) >> 15;
        } else if (e->level > 0x6000) {
            if (shift < 10u) step /= 4;
            else if (shift >= 11u) inc >>= 2;
            else { step /= 2; inc >>= 1; }
        }
    }
    if (rate != never && inc == 0) inc = 1;
    e->counter += inc;
    if (!(e->counter & 0x8000u)) return;
    e->counter = 0;
    e->level += step;
    if (!decrease) e->level = clamp16(e->level);
    else if (negative) e->level = e->level > 0 ? 0 : clamp16(e->level);
    else if (e->level < 0) e->level = 0;
}

static void adsr_step(voice_t *v, uint32_t n) {
    const uint32_t a = reg32(n * 16u + 8u);
    switch (v->phase) {
    case ENV_ATTACK:
        envelope_step(&v->env, (a >> 8) & 0x7Fu, 0x7Fu, a & 0x8000u, false, false);
        if (v->env.level >= 0x7FFF) { v->phase = ENV_DECAY; v->env.counter = 0; }
        break;
    case ENV_DECAY:
        envelope_step(&v->env, ((a >> 4) & 0xFu) << 2, 0x7Fu, true, true, false);
        if (v->env.level <= (int32_t)((a & 0xFu) + 1u) * 0x800) { v->phase = ENV_SUSTAIN; v->env.counter = 0; }
        break;
    case ENV_SUSTAIN:
        envelope_step(&v->env, (a >> 22) & 0x7Fu, 0x7Fu, a >> 31, (a >> 30) & 1u, false);
        break;
    case ENV_RELEASE:
        envelope_step(&v->env, ((a >> 16) & 0x1Fu) << 2, 0x7Cu, (a >> 21) & 1u, true, false);
        if (v->env.level == 0) v->phase = ENV_OFF;
        break;
    default: break;
    }
}

/* Volume registers hold either a fixed level or a sweep. */
static int32_t volume(envelope_t *e, uint16_t r) {
    if (!(r & 0x8000u)) e->level = (int16_t)(r << 1);
    else envelope_step(e, r & 0x7Fu, 0x7Fu, r & 0x4000u, r & 0x2000u, r & 0x1000u);
    return e->level;
}

/* ---------------------------------------------------------------- voices -- */

static void decode_block(voice_t *v) {
    static const int32_t pos[5] = { 0, 60, 115, 98, 122 }, neg[5] = { 0, 0, -52, -55, -60 };
    const uint8_t *b = &ram[v->addr & (RAM_SIZE - 16u)];
    const uint32_t filter = ((b[0] >> 4) & 7u) > 4u ? 4u : (b[0] >> 4) & 7u;
    const uint32_t shift = (b[0] & 15u) > 12u ? 9u : b[0] & 15u;
    check_irq(v->addr, 16);

    memmove(v->pcm, v->pcm + BLOCK_SAMPLES, 3 * sizeof(v->pcm[0]));
    int32_t s1 = v->pcm[2], s2 = v->pcm[1];
    for (int i = 0; i < BLOCK_SAMPLES; i++) {
        const uint32_t nibble = (uint32_t)(b[2 + i / 2] >> ((i & 1) * 4)) & 15u;
        int32_t s = (int16_t)(nibble << 12) >> shift;
        s = clamp16(s + ((s1 * pos[filter] + s2 * neg[filter] + 32) >> 6));
        v->pcm[3 + i] = (int16_t)s;
        s2 = s1;
        s1 = s;
    }
    v->flags = b[1];
    if ((v->flags & 4u) && !v->repeat_fixed) v->repeat = v->addr;
}

static void next_block(voice_t *v, uint32_t n) {
    v->addr = (v->addr + 16u) & (RAM_SIZE - 1u);
    if (v->flags & 1u) {                /* loop end */
        spu.endx |= 1u << n;
        v->addr = v->repeat;
        if (!(v->flags & 2u)) { v->phase = ENV_OFF; v->env.level = 0; }
    }
    decode_block(v);
}

static void key_on(uint32_t n) {
    voice_t *v = &spu.voice[n];
    v->addr = reg(n * 16u + 6u) * 8u & ~15u;
    /* The repeat address keeps the value written before the key on: the sound
     * effects have no loop start flag and rely on it. */
    v->repeat_fixed = false;
    v->pos = 0;
    v->phase = ENV_ATTACK;
    v->env.level = 0;
    v->env.counter = 0;
    memset(v->pcm, 0, sizeof(v->pcm));
    spu.endx &= ~(1u << n);
    decode_block(v);
}

static void voice_sample(uint32_t n) {
    voice_t *v = &spu.voice[n];
    /* A silent voice matters only if the program waits for its address. */
    if (v->phase == ENV_OFF && !(reg(R_CNT) & CNT_IRQ)) { v->out = 0; return; }

    int32_t s;
    if (reg32(R_NON) >> n & 1u) {
        s = spu.noise;
    } else {
        const int16_t *p = &v->pcm[v->pos >> 12];
        const uint32_t i = (v->pos >> 4) & 0xFFu;
        s = (k_gauss[0x0FF - i] * p[0] >> 15) + (k_gauss[0x1FF - i] * p[1] >> 15) +
            (k_gauss[0x100 + i] * p[2] >> 15) + (k_gauss[i] * p[3] >> 15);
    }
    v->out = s * v->env.level >> 15;
    adsr_step(v, n);

    uint32_t step = reg(n * 16u + 4u);
    if (n && (reg32(R_PMON) >> n & 1u))
        step = (uint32_t)((int16_t)step * (spu.voice[n - 1].out + 0x8000) >> 15) & 0xFFFFu;
    v->pos += step > 0x3FFFu ? 0x4000u : step;
    if ((v->pos >> 12) >= BLOCK_SAMPLES) {
        v->pos -= BLOCK_SAMPLES << 12;
        next_block(v, n);
    }
}

static void noise_step(void) {
    const uint32_t cnt = reg(R_CNT);
    const int32_t reload = 0x20000 >> ((cnt >> 10) & 15u);
    spu.noise_timer -= 4 + (int32_t)((cnt >> 8) & 3u);
    if (spu.noise_timer >= 0) return;
    const uint32_t l = (uint32_t)spu.noise;
    spu.noise = (int16_t)(l << 1 | ((l >> 15 ^ l >> 12 ^ l >> 11 ^ l >> 10 ^ 1u) & 1u));
    spu.noise_timer += reload;
    if (spu.noise_timer < 0) spu.noise_timer += reload;
}

/* ---------------------------------------------------------------- reverb -- */

enum { dAPF1, dAPF2, vIIR, vCOMB1, vCOMB2, vCOMB3, vCOMB4, vWALL, vAPF1, vAPF2, mSAME, mCOMB1 = 12,
       mCOMB2 = 14, dSAME = 16, mDIFF = 18, mCOMB3 = 20, mCOMB4 = 22, dDIFF = 24, mAPF1 = 26,
       mAPF2 = 28, vIN = 30 };

static inline int32_t rev_vol(int r) { return (int16_t)reg(R_REVERB + (uint32_t)r * 2u); }
static inline uint32_t rev_reg_addr(int r) { return reg(R_REVERB + (uint32_t)r * 2u) * 8u; }

/* Addresses are relative to the cursor and wrap inside the work area. */
static uint32_t rev_wrap(uint32_t offset) {
    const uint32_t base = reg(R_ESA) * 8u, size = RAM_SIZE - base;
    return base + (spu.rev_addr - base + offset) % size;
}
static int32_t rev_get(uint32_t offset) { return ram_get(rev_wrap(offset)); }
static void rev_set(uint32_t offset, int32_t v) {
    if (reg(R_CNT) & CNT_REVERB) ram_set(rev_wrap(offset), (uint32_t)clamp16(v));
}

static int32_t fir39(const int32_t *ring, uint32_t newest) {
    int32_t sum = 0;
    for (uint32_t i = 0; i < 39u; i++) sum += k_reverb_fir[i] * ring[(newest - i) & 63u] >> 1;
    return sum >> 14;
}

static int32_t reflect(int m, int d, int32_t in) {
    const uint32_t a = rev_reg_addr(m);
    const int32_t old = rev_get(a - 2u);
    const int32_t v = clamp16(in + (rev_get(rev_reg_addr(d)) * rev_vol(vWALL) >> 15) - old);
    const int32_t r = clamp16((v * rev_vol(vIIR) >> 15) + old);
    rev_set(a, r);
    return r;
}

static int32_t all_pass(int32_t in, int m, int d, int vol) {
    const uint32_t a = rev_reg_addr(m);
    const int32_t delayed = rev_get(a - rev_reg_addr(d));
    const int32_t v = clamp16(in - (delayed * rev_vol(vol) >> 15));
    rev_set(a, v);
    return clamp16((v * rev_vol(vol) >> 15) + delayed);
}

/* The unit runs at 22050 Hz: left on even samples, right on odd ones. */
static void reverb_step(const int32_t in[2], int32_t out[2]) {
    const uint32_t p = ++spu.rev_pos & 63u, ch = spu.rev_pos & 1u;
    const int c = (int)ch;
    for (int i = 0; i < 2; i++) { spu.rev_in[i][p] = clamp16(in[i]); spu.rev_out[i][p] = 0; }

    const int32_t s = clamp16(fir39(spu.rev_in[c], p)) * rev_vol(vIN + c) >> 15;
    reflect(mSAME + c, dSAME + c, s);
    reflect(mDIFF + c, dDIFF + (c ^ 1), s);
    int32_t v = clamp16((rev_get(rev_reg_addr(mCOMB1 + c)) * rev_vol(vCOMB1) >> 15) +
                        (rev_get(rev_reg_addr(mCOMB2 + c)) * rev_vol(vCOMB2) >> 15) +
                        (rev_get(rev_reg_addr(mCOMB3 + c)) * rev_vol(vCOMB3) >> 15) +
                        (rev_get(rev_reg_addr(mCOMB4 + c)) * rev_vol(vCOMB4) >> 15));
    v = all_pass(v, mAPF1 + c, dAPF1, vAPF1);
    v = all_pass(v, mAPF2 + c, dAPF2, vAPF2);
    spu.rev_out[c][p] = v;
    if (ch) {
        spu.rev_addr += 2u;
        if (spu.rev_addr >= RAM_SIZE) spu.rev_addr = reg(R_ESA) * 8u;
    }
    for (int i = 0; i < 2; i++)
        out[i] = clamp16(fir39(spu.rev_out[i], p) * 2) * (int16_t)reg(R_EVOL + (uint32_t)i * 2u) >> 15;
}

/* ----------------------------------------------------------------- mixer -- */

static void make_sample(void) {
    const uint32_t cnt = reg(R_CNT), eon = reg32(R_EON);
    int32_t mix[2] = { 0, 0 }, rev[2] = { 0, 0 }, wet[2], cd[2] = { 0, 0 };

    noise_step();
    for (uint32_t n = 0; n < VOICES; n++) {
        voice_t *v = &spu.voice[n];
        voice_sample(n);
        for (uint32_t i = 0; i < 2; i++) {
            const int32_t s = v->out * volume(&v->vol[i], reg(n * 16u + i * 2u)) >> 15;
            mix[i] += s;
            if (eon >> n & 1u) rev[i] += s;
        }
    }
    if (!(cnt & CNT_UNMUTE)) mix[0] = mix[1] = rev[0] = rev[1] = 0;

    if (spu.cd_delay) {
        spu.cd_delay--;
    } else if (spu.cd_read != spu.cd_write) {
        const int16_t *f = spu.cd[spu.cd_read++ & ((1u << 14) - 1u)];
        cd[0] = f[0];
        cd[1] = f[1];
    }

    /* The last 1 KB of four signals is kept in sound RAM for the program. */
    ram_set(0x000u + spu.capture, (uint32_t)cd[0]);
    ram_set(0x400u + spu.capture, (uint32_t)cd[1]);
    ram_set(0x800u + spu.capture, (uint32_t)clamp16(spu.voice[1].out));
    ram_set(0xC00u + spu.capture, (uint32_t)clamp16(spu.voice[3].out));
    for (uint32_t b = 0; b < 0x1000u; b += 0x400u) check_irq(b + spu.capture, 2);
    spu.capture = (spu.capture + 2u) & 0x3FFu;

    for (uint32_t i = 0; i < 2; i++) {
        const int32_t s = cd[i] * (int16_t)reg(R_CDVOL + i * 2u) >> 15;
        if (cnt & CNT_CD) mix[i] += s;
        if ((cnt & CNT_CD) && (cnt & CNT_CD_REVERB)) rev[i] += s;
    }
    reverb_step(rev, wet);

    if (spu.out_count == sizeof(spu.out) / sizeof(spu.out[0])) return;
    int16_t *out = spu.out[spu.out_count++];
    for (uint32_t i = 0; i < 2; i++)
        out[i] = (int16_t)clamp16(clamp16(mix[i] + wet[i]) * volume(&spu.mvol[i], reg(R_MVOL + i * 2u)) >> 15);
}

void ps1_spu_run(uint64_t now) {
    while (now - spu.last >= CYCLES_PER_SAMPLE) {
        spu.last += CYCLES_PER_SAMPLE;
        make_sample();
    }
}

/* Only sound RAM interrupts need the SPU to keep up between accesses. */
uint64_t ps1_spu_next_event(void) {
    if ((reg(R_CNT) & (CNT_ENABLE | CNT_IRQ)) != (CNT_ENABLE | CNT_IRQ) || spu.irq) return PS1_NO_EVENT;
    return spu.last + 32u * CYCLES_PER_SAMPLE;
}

void ps1_spu_reset(void) {
    memset(&spu, 0, sizeof(spu));
    memset(ram, 0, sizeof(ram));
    memset(regs, 0, sizeof(regs));
    spu.noise = 1;
}

/* CD audio at 44100 Hz. A short head start absorbs the jitter between the
 * drive, which delivers whole sectors, and the mixer. */
void ps1_spu_push_cd(int16_t left, int16_t right) {
    if (spu.cd_read == spu.cd_write) spu.cd_delay = 441;
    if (spu.cd_write - spu.cd_read >= 1u << 14) return;
    int16_t *f = spu.cd[spu.cd_write++ & ((1u << 14) - 1u)];
    f[0] = left;
    f[1] = right;
}

/* ------------------------------------------------------------ registers -- */

static void ram_write_next(uint32_t v) {
    check_irq(spu.transfer, 2);
    ram_set(spu.transfer, v);
    spu.transfer = (spu.transfer + 2u) & (RAM_SIZE - 1u);
}

void ps1_spu_dma_write(uint32_t word) { ram_write_next(word); ram_write_next(word >> 16); }

uint32_t ps1_spu_dma_read(void) {
    check_irq(spu.transfer, 4);
    const uint32_t v = (uint16_t)ram_get(spu.transfer) | (uint32_t)(uint16_t)ram_get(spu.transfer + 2u) << 16;
    spu.transfer = (spu.transfer + 4u) & (RAM_SIZE - 1u);
    return v;
}

uint16_t ps1_spu_read(uint32_t addr) {
    const uint32_t off = addr & 0x3FEu;
    ps1_spu_run(ps1_hw_now());
    if (off < VOICES * 16u) {
        const voice_t *v = &spu.voice[off >> 4];
        if ((off & 15u) == 12u) return (uint16_t)v->env.level;
        if ((off & 15u) == 14u) return (uint16_t)(v->repeat >> 3);
        return reg(off);
    }
    if (off >= R_VOLX && off < R_VOLX + VOICES * 4u)
        return (uint16_t)spu.voice[(off - R_VOLX) >> 2].vol[off >> 1 & 1u].level;
    switch (off) {
    case R_ENDX:     return (uint16_t)spu.endx;
    case R_ENDX + 2: return (uint16_t)(spu.endx >> 16);
    case R_MVOLX: case R_MVOLX + 2: return (uint16_t)spu.mvol[off >> 1 & 1u].level;
    case R_STAT: {
        const uint32_t cnt = reg(R_CNT), mode = cnt >> 4 & 3u;
        return (uint16_t)((cnt & 0x3Fu) | (spu.irq ? 0x40u : 0u) | (mode >= 2u ? 0x80u : 0u) |
                          (mode == 2u ? 0x100u : 0u) | (mode == 3u ? 0x200u : 0u) |
                          (spu.capture >= 0x200u ? 0x800u : 0u));
    }
    default: return reg(off);
    }
}

void ps1_spu_write(uint32_t addr, uint16_t value) {
    const uint32_t off = addr & 0x3FEu;
    ps1_spu_run(ps1_hw_now());
    regs[off >> 1] = value;
    if (off < VOICES * 16u) {
        voice_t *v = &spu.voice[off >> 4];
        if ((off & 15u) == 12u) v->env.level = (int16_t)value;
        else if ((off & 15u) == 14u) { v->repeat = value * 8u & ~15u; v->repeat_fixed = true; }
        return;
    }
    switch (off) {
    case R_KON: case R_KON + 2: case R_KOFF: case R_KOFF + 2: {
        uint32_t bits = off & 2u ? (uint32_t)(value & 0xFFu) << 16 : value;
        for (uint32_t n = 0; bits; n++, bits >>= 1) {
            if (!(bits & 1u)) continue;
            if (off < R_KOFF) key_on(n);
            else if (spu.voice[n].phase != ENV_OFF) {
                spu.voice[n].phase = ENV_RELEASE;
                spu.voice[n].env.counter = 0;
            }
        }
        break;
    }
    case R_ENDX: case R_ENDX + 2: spu.endx = 0; break;
    case R_ESA:  spu.rev_addr = value * 8u; break;
    case R_TSA:  spu.transfer = value * 8u; break;
    case R_DATA: ram_write_next(value); break;
    case R_CNT:  if (!(value & CNT_IRQ)) spu.irq = false; break;
    default: break;
    }
}

/* ------------------------------------------------------------ host output -- */

/* Samples follow the guest clock, the sound card its own. While the queue stays
 * near its target they are passed through untouched; when it drifts away, the
 * pitch is bent by up to 0.5% until it is centered again. */
void ps1_spu_vblank(void) {
    static int16_t hist[4][2];          /* last samples of the previous frame */
    static double frac = 0.0;
    static bool bending = false;
    static int16_t out[4200][2];

    ps1_spu_run(ps1_hw_now());
    const uint32_t count = spu.out_count;
    spu.out_count = 0;
    const int32_t queued = platform_audio_queued();
    if (queued < 0 || count == 0 || ps1_gpu_loading_removed()) return;      /* faster than the sound: silence */

    const double err = ((double)queued - PLATFORM_AUDIO_TARGET) / PLATFORM_AUDIO_TARGET;
    if (err > 0.4 || err < -0.4) bending = true;
    else if (bending && err < 0.05 && err > -0.05) { bending = false; frac = 0.0; }
    if (!bending) {
        /* Same two samples of delay as the interpolator below. */
        const uint32_t head = count < 2u ? count : 2u;
        memcpy(out, hist[2], head * sizeof(out[0]));
        memcpy(out + head, spu.out, (count - head) * sizeof(out[0]));
        platform_audio_write(&out[0][0], count);
    } else {
        const double step = 1.0 + 0.005 * (err > 1.0 ? 1.0 : err < -1.0 ? -1.0 : err);
        uint32_t n = 0;
        for (; frac < (double)count && n < 4200u; frac += step) {
            const int32_t i = (int32_t)frac;
            const double t = frac - i;
            for (int c = 0; c < 2; c++) {
                double p[4];
                for (int k = 0; k < 4; k++) p[k] = i + k < 3 ? hist[i + k + 1][c] : spu.out[i + k - 3][c];
                const double a = 0.5 * (p[3] - p[0]) + 1.5 * (p[1] - p[2]);
                const double b = p[0] - 2.5 * p[1] + 2.0 * p[2] - 0.5 * p[3];
                const double v = ((a * t + b) * t + 0.5 * (p[2] - p[0])) * t + p[1];
                out[n][c] = (int16_t)clamp16((int32_t)v);
            }
            n++;
        }
        frac -= count;
        if (frac < 0.0) frac = 0.0;
        platform_audio_write(&out[0][0], n);
    }
    for (uint32_t k = 0; k < 4u && count >= 4u; k++) memcpy(hist[k], spu.out[count - 4u + k], sizeof(hist[k]));
}
