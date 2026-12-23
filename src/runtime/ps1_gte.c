/* GTE (COP2): the PS1 geometry engine, in the hardware's own fixed point.
 *
 * cop2d[] and cop2c[] hold the registers as the CPU sees them. Recompiled code
 * stores control registers directly, so narrow ones are truncated on use. */

#include "ps1_subpixel.h"
#include "ps1_runtime.h"
#include <stdbool.h>

/* Data registers */
enum { VXY0 = 0, RGBC = 6, OTZ = 7, IR0 = 8, IR1, IR2, IR3, SXY0, SXY1, SXY2, SXYP,
       SZ0, SZ1, SZ2, SZ3, RGB0, RGB1, RGB2, MAC0 = 24, IRGB = 28, ORGB, LZCS, LZCR };
/* Control registers: three groups of { 3x3 matrix, vector } then the rest */
enum { RT = 0, TR = 5, LLM = 8, BK = 13, LCM = 16, FC = 21, OFX = 24, OFY, H, DQA, DQB,
       ZSF3, ZSF4, FLAG };

#define FLAG_SF     0x00001000u         /* IR0 */
#define FLAG_SY2    0x00002000u
#define FLAG_SX2    0x00004000u
#define FLAG_MAC0_N 0x00008000u
#define FLAG_MAC0_P 0x00010000u
#define FLAG_DIV    0x00020000u
#define FLAG_SZ     0x00040000u         /* SZ3 or OTZ */
#define FLAG_COLOR  0x00200000u         /* R; G and B follow downwards */
#define FLAG_IR     0x01000000u         /* IR1; IR2 and IR3 follow downwards */
#define FLAG_MAC_N  0x08000000u         /* MAC1; MAC2 and MAC3 follow downwards */
#define FLAG_MAC_P  0x40000000u
#define FLAG_ERROR  0x7F87E000u         /* bits summarized in bit 31 */

typedef struct {
    uint32_t *d, *c;
    uint32_t  flag;
    int       shift;                    /* 12 with sf=1, else 0 */
    int32_t   lo;                       /* lower IR limit: 0 with lm=1 */
} gte_t;

typedef struct { int32_t v[3]; } vec3_t;
typedef struct { int32_t m[3][3]; } mat3_t;

static inline int32_t s16(uint32_t v) { return (int16_t)v; }

/* ------------------------------------------------------- limiters & flags -- */

static int32_t limit(gte_t *g, int64_t v, int32_t lo, int32_t hi, uint32_t flag) {
    if (v < lo) { g->flag |= flag; return lo; }
    if (v > hi) { g->flag |= flag; return hi; }
    return (int32_t)v;
}

/* MAC1-3 accumulate in 44 bits; every partial sum is checked and wrapped. */
static int64_t acc44(gte_t *g, int i, int64_t v) {
    if (v > INT64_C(0x7FFFFFFFFFF)) g->flag |= FLAG_MAC_P >> i;
    else if (v < -INT64_C(0x80000000000)) g->flag |= FLAG_MAC_N >> i;
    return (int64_t)((uint64_t)v << 20) >> 20;
}

static int64_t check_mac0(gte_t *g, int64_t v) {
    if (v > INT32_MAX) g->flag |= FLAG_MAC0_P;
    else if (v < INT32_MIN) g->flag |= FLAG_MAC0_N;
    return v;
}

static void set_mac(gte_t *g, int i, int64_t v) {
    g->d[MAC0 + 1 + i] = (uint32_t)(int32_t)(acc44(g, i, v) >> g->shift);
}

static void set_ir(gte_t *g, int i, int64_t v, int32_t lo) {
    g->d[IR1 + i] = (uint32_t)limit(g, v, lo, 0x7FFF, FLAG_IR >> i);
}

static void set_mac_ir(gte_t *g, int i, int64_t v) {
    set_mac(g, i, v);
    set_ir(g, i, (int32_t)g->d[MAC0 + 1 + i], g->lo);
}

/* --------------------------------------------------------------- operands -- */

static vec3_t vertex(const gte_t *g, int n) {
    const uint32_t xy = g->d[VXY0 + n * 2];
    return (vec3_t){ { s16(xy), s16(xy >> 16), s16(g->d[VXY0 + n * 2 + 1]) } };
}
static vec3_t ir_vector(const gte_t *g) {
    return (vec3_t){ { s16(g->d[IR1]), s16(g->d[IR2]), s16(g->d[IR3]) } };
}
static vec3_t control_vector(const gte_t *g, int reg) {
    return (vec3_t){ { (int32_t)g->c[reg], (int32_t)g->c[reg + 1], (int32_t)g->c[reg + 2] } };
}
static mat3_t matrix(const gte_t *g, int reg) {
    const uint32_t *c = &g->c[reg];
    return (mat3_t){ { { s16(c[0]), s16(c[0] >> 16), s16(c[1]) },
                       { s16(c[1] >> 16), s16(c[2]), s16(c[2] >> 16) },
                       { s16(c[3]), s16(c[3] >> 16), s16(c[4]) } } };
}

static int64_t row_product(gte_t *g, int i, int32_t t, const mat3_t *m, const vec3_t *v) {
    int64_t a = (int64_t)t * 4096;
    for (int k = 0; k < 3; k++) a = acc44(g, i, a + (int64_t)m->m[i][k] * v->v[k]);
    return a;
}

static void transform(gte_t *g, const vec3_t *t, const mat3_t *m, const vec3_t *v) {
    for (int i = 0; i < 3; i++) set_mac_ir(g, i, row_product(g, i, t->v[i], m, v));
}

/* ------------------------------------------------------------ perspective -- */

/* H / SZ3 as 1.16, by the hardware's table-seeded Newton-Raphson step. */
static uint32_t divide(gte_t *g, uint32_t h, uint32_t sz) {
    if (h >= sz * 2u) { g->flag |= FLAG_DIV; return 0x1FFFF; }
    int z = 0;
    while (!((sz << z) & 0x8000u)) z++;
    const uint32_t n = h << z, d = sz << z, i = (d - 0x7FC0u) >> 7;
    const int32_t seed = (int32_t)((0x40000u / (i + 0x100u) + 1u) / 2u) - 0x101;
    const uint32_t u = (uint32_t)(seed < 0 ? 0 : seed) + 0x101u;
    const uint32_t r = (0x2000080u - d * u) >> 8;
    const uint32_t q = (0x0000080u + r * u) >> 8;
    const uint64_t res = ((uint64_t)n * q + 0x8000u) >> 16;
    return res > 0x1FFFF ? 0x1FFFF : (uint32_t)res;
}

static void rtp(gte_t *g, int n, bool last) {
    const mat3_t m = matrix(g, RT);
    const vec3_t v = vertex(g, n), t = control_vector(g, TR);
    const int64_t exact[2] = { row_product(g, 0, t.v[0], &m, &v), row_product(g, 1, t.v[1], &m, &v) };
    set_mac_ir(g, 0, exact[0]);
    set_mac_ir(g, 1, exact[1]);

    /* IR3 is clamped like the others, but its flag always tests MAC3 >> 12. */
    const int64_t z = row_product(g, 2, t.v[2], &m, &v);
    set_mac(g, 2, z);
    const int32_t mac3 = (int32_t)g->d[MAC0 + 3], depth = (int32_t)(z >> 12);
    g->d[IR3] = (uint32_t)(mac3 < g->lo ? g->lo : mac3 > 0x7FFF ? 0x7FFF : mac3);
    if (depth < -0x8000 || depth > 0x7FFF) g->flag |= FLAG_IR >> 2;

    g->d[SZ0] = g->d[SZ1]; g->d[SZ1] = g->d[SZ2]; g->d[SZ2] = g->d[SZ3];
    g->d[SZ3] = (uint32_t)limit(g, depth, 0, 0xFFFF, FLAG_SZ);

    const int64_t q = divide(g, g->c[H] & 0xFFFFu, g->d[SZ3]);
    const int64_t x = check_mac0(g, q * s16(g->d[IR1]) + (int32_t)g->c[OFX]);
    const int64_t y = check_mac0(g, q * s16(g->d[IR2]) + (int32_t)g->c[OFY]);
    const int32_t sx = limit(g, x >> 16, -0x400, 0x3FF, FLAG_SX2);
    const int32_t sy = limit(g, y >> 16, -0x400, 0x3FF, FLAG_SY2);
    g->d[SXY0] = g->d[SXY1]; g->d[SXY1] = g->d[SXY2];
    g->d[SXY2] = ((uint32_t)sx & 0xFFFFu) | (uint32_t)sy << 16;
    g->d[MAC0] = (uint32_t)y;
    if (ps1_subpixel_on) {              /* the same projection without rounding */
        const double w = (double)z / 4096.0, k = w > 0.0 ? (double)(g->c[H] & 0xFFFFu) / w : 0.0;
        ps1_subpixel_projected(g->d[SXY2], exact[0] / 4096.0 * k + (int32_t)g->c[OFX] / 65536.0,
                               exact[1] / 4096.0 * k + (int32_t)g->c[OFY] / 65536.0, w);
    }

    if (last) {                         /* depth cueing factor */
        const int64_t p = check_mac0(g, q * s16(g->c[DQA]) + (int32_t)g->c[DQB]);
        g->d[MAC0] = (uint32_t)p;
        g->d[IR0] = (uint32_t)limit(g, p >> 12, 0, 0x1000, FLAG_SF);
    }
}

static void nclip(gte_t *g) {
    int64_t x[3], y[3];
    for (int i = 0; i < 3; i++) { x[i] = s16(g->d[SXY0 + i]); y[i] = s16(g->d[SXY0 + i] >> 16); }
    g->d[MAC0] = (uint32_t)check_mac0(g, x[0] * (y[1] - y[2]) + x[1] * (y[2] - y[0]) + x[2] * (y[0] - y[1]));
    /* A small polygon must not disappear because its rounded vertices are in line. */
    if (ps1_subpixel_on && g->d[MAC0] == 0) g->d[MAC0] = (uint32_t)ps1_subpixel_area(&g->d[SXY0]);
}

static void average_z(gte_t *g, int first, int factor) {
    uint32_t sum = 0;
    for (int i = first; i <= SZ3; i++) sum += g->d[i];
    const int64_t v = check_mac0(g, (int64_t)s16(g->c[factor]) * sum);
    g->d[MAC0] = (uint32_t)v;
    g->d[OTZ] = (uint32_t)limit(g, v >> 12, 0, 0xFFFF, FLAG_SZ);
}

/* --------------------------------------------------------------- lighting -- */

static void push_color(gte_t *g) {
    uint32_t out = g->d[RGBC] & 0xFF000000u;
    for (int i = 0; i < 3; i++)
        out |= (uint32_t)limit(g, (int32_t)g->d[MAC0 + 1 + i] >> 4, 0, 0xFF, FLAG_COLOR >> i) << (i * 8);
    g->d[RGB0] = g->d[RGB1]; g->d[RGB1] = g->d[RGB2]; g->d[RGB2] = out;
}

/* a + (FC - a) * IR0, for a component `a` that has not been shifted yet. */
static void depth_cue(gte_t *g, int i, int64_t a) {
    set_mac(g, i, (int64_t)(int32_t)g->c[FC + i] * 4096 - a);
    set_ir(g, i, (int32_t)g->d[MAC0 + 1 + i], -0x8000);
    set_mac_ir(g, i, (int64_t)s16(g->d[IR1 + i]) * s16(g->d[IR0]) + a);
}

static inline int64_t channel(uint32_t rgb, int i) { return (rgb >> (i * 8)) & 0xFFu; }

static void light_direction(gte_t *g, int n) {
    const mat3_t m = matrix(g, LLM);
    const vec3_t v = vertex(g, n), none = { { 0, 0, 0 } };
    transform(g, &none, &m, &v);
}
static void light_color(gte_t *g) {
    const mat3_t m = matrix(g, LCM);
    const vec3_t v = ir_vector(g), bk = control_vector(g, BK);
    transform(g, &bk, &m, &v);
}
/* Modulates by the primitive color, optionally with depth cueing. */
static void shade(gte_t *g, bool cue) {
    for (int i = 0; i < 3; i++) {
        const int64_t a = channel(g->d[RGBC], i) * s16(g->d[IR1 + i]) * 16;
        if (cue) depth_cue(g, i, a); else set_mac_ir(g, i, a);
    }
}

static void normal_color(gte_t *g, int vertices, bool modulate, bool cue) {
    for (int n = 0; n < vertices; n++) {
        light_direction(g, n);
        light_color(g);
        if (modulate) shade(g, cue);
        push_color(g);
    }
}

/* ------------------------------------------------------- general purpose -- */

static void mvmva(gte_t *g, uint32_t op) {
    const uint32_t mx = (op >> 17) & 3u, vx = (op >> 15) & 3u, tv = (op >> 13) & 3u;
    const vec3_t v = vx == 3u ? ir_vector(g) : vertex(g, (int)vx);
    vec3_t t = { { 0, 0, 0 } };
    mat3_t m;
    if (tv != 3u) t = control_vector(g, TR + (int)tv * 8);
    if (mx != 3u) {
        m = matrix(g, (int)mx * 8);
    } else {                            /* reserved selector: reads other buses */
        const int32_t r = (int32_t)(g->d[RGBC] & 0xFFu) << 4;
        const int32_t r13 = s16(g->c[RT + 1]), r22 = s16(g->c[RT + 2]);
        m = (mat3_t){ { { -r, r, s16(g->d[IR0]) }, { r13, r13, r13 }, { r22, r22, r22 } } };
    }
    if (tv != 2u) { transform(g, &t, &m, &v); return; }

    /* Far color is broken in hardware: the first product and the vector only
     * affect the flags, the result is the sum of the other two products. */
    for (int i = 0; i < 3; i++) {
        const int64_t a = acc44(g, i, (int64_t)t.v[i] * 4096 + (int64_t)m.m[i][0] * v.v[0]);
        limit(g, (int32_t)(a >> g->shift), -0x8000, 0x7FFF, FLAG_IR >> i);
        const int64_t b = acc44(g, i, (int64_t)m.m[i][1] * v.v[1]);
        set_mac_ir(g, i, b + (int64_t)m.m[i][2] * v.v[2]);
    }
}

static void outer_product(gte_t *g) {
    const int64_t d1 = s16(g->c[RT]), d2 = s16(g->c[RT + 2]), d3 = s16(g->c[RT + 4]);
    const vec3_t v = ir_vector(g);
    set_mac_ir(g, 0, d2 * v.v[2] - d3 * v.v[1]);
    set_mac_ir(g, 1, d3 * v.v[0] - d1 * v.v[2]);
    set_mac_ir(g, 2, d1 * v.v[1] - d2 * v.v[0]);
}

void ps1_gte_command(ps1_cpu_context_t *ctx, uint32_t op) {
    gte_t state = { ctx->cop2d, ctx->cop2c, 0, (op & 0x80000u) ? 12 : 0, (op & 0x400u) ? 0 : -0x8000 };
    gte_t *const g = &state;

    switch (op & 0x3Fu) {
    case 0x01: rtp(g, 0, true); break;                                      /* RTPS */
    case 0x06: nclip(g); break;                                             /* NCLIP */
    case 0x0C: outer_product(g); break;                                     /* OP */
    case 0x10:                                                              /* DPCS */
        for (int i = 0; i < 3; i++) depth_cue(g, i, channel(g->d[RGBC], i) << 16);
        push_color(g);
        break;
    case 0x11:                                                              /* INTPL */
        for (int i = 0; i < 3; i++) depth_cue(g, i, (int64_t)s16(g->d[IR1 + i]) * 4096);
        push_color(g);
        break;
    case 0x12: mvmva(g, op); break;                                         /* MVMVA */
    case 0x13: normal_color(g, 1, true, true); break;                       /* NCDS */
    case 0x14: light_color(g); shade(g, true); push_color(g); break;        /* CDP */
    case 0x16: normal_color(g, 3, true, true); break;                       /* NCDT */
    case 0x1B: normal_color(g, 1, true, false); break;                      /* NCCS */
    case 0x1C: light_color(g); shade(g, false); push_color(g); break;       /* CC */
    case 0x1E: normal_color(g, 1, false, false); break;                     /* NCS */
    case 0x20: normal_color(g, 3, false, false); break;                     /* NCT */
    case 0x28:                                                              /* SQR */
        for (int i = 0; i < 3; i++) set_mac_ir(g, i, (int64_t)s16(g->d[IR1 + i]) * s16(g->d[IR1 + i]));
        break;
    case 0x29: shade(g, true); push_color(g); break;                        /* DCPL */
    case 0x2A:                                                              /* DPCT */
        for (int n = 0; n < 3; n++) {
            const uint32_t rgb = g->d[RGB0];
            for (int i = 0; i < 3; i++) depth_cue(g, i, channel(rgb, i) << 16);
            push_color(g);
        }
        break;
    case 0x2D: average_z(g, SZ1, ZSF3); break;                              /* AVSZ3 */
    case 0x2E: average_z(g, SZ0, ZSF4); break;                              /* AVSZ4 */
    case 0x30: rtp(g, 0, false); rtp(g, 1, false); rtp(g, 2, true); break;  /* RTPT */
    case 0x3D:                                                              /* GPF */
        for (int i = 0; i < 3; i++) set_mac_ir(g, i, (int64_t)s16(g->d[IR1 + i]) * s16(g->d[IR0]));
        push_color(g);
        break;
    case 0x3E:                                                              /* GPL */
        for (int i = 0; i < 3; i++)
            set_mac_ir(g, i, (int64_t)(int32_t)g->d[MAC0 + 1 + i] * (INT64_C(1) << g->shift) +
                             (int64_t)s16(g->d[IR1 + i]) * s16(g->d[IR0]));
        push_color(g);
        break;
    case 0x3F: normal_color(g, 3, true, false); break;                      /* NCCT */
    default: break;
    }
    ctx->cop2c[FLAG] = g->flag | ((g->flag & FLAG_ERROR) ? 0x80000000u : 0u);
}

/* ------------------------------------------------------------- registers -- */

uint32_t ps1_gte_read_data(ps1_cpu_context_t *ctx, uint8_t reg) {
    const uint32_t *const d = ctx->cop2d;
    switch (reg & 31u) {
    case SXYP: return d[SXY2];
    case IRGB: case ORGB: {             /* IR1-3 as 5:5:5 */
        uint32_t out = 0;
        for (int i = 0; i < 3; i++) {
            const int32_t v = s16(d[IR1 + i]) >> 7;
            out |= (uint32_t)(v < 0 ? 0 : v > 31 ? 31 : v) << (i * 5);
        }
        return out;
    }
    default: return d[reg & 31u];
    }
}

void ps1_gte_write_data(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    uint32_t *const d = ctx->cop2d;
    switch (reg & 31u) {
    case 1: case 3: case 5: case IR0: case IR1: case IR2: case IR3:
        d[reg & 31u] = (uint32_t)s16(val);
        break;
    case OTZ: case SZ0: case SZ1: case SZ2: case SZ3:
        d[reg & 31u] = val & 0xFFFFu;
        break;
    case SXYP: d[SXY0] = d[SXY1]; d[SXY1] = d[SXY2]; d[SXY2] = val; break;
    case IRGB: for (int i = 0; i < 3; i++) d[IR1 + i] = ((val >> (i * 5)) & 31u) << 7; break;
    case LZCS: {                        /* LZCR: leading bits equal to the sign */
        const uint32_t v = val & 0x80000000u ? ~val : val;
        uint32_t n = 0;
        while (n < 32u && !(v & (0x80000000u >> n))) n++;
        d[LZCS] = val;
        d[LZCR] = n;
        break;
    }
    case ORGB: case LZCR: break;        /* read only */
    default: d[reg & 31u] = val; break;
    }
}

uint32_t ps1_gte_read_control(ps1_cpu_context_t *ctx, uint8_t reg) {
    const uint32_t v = ctx->cop2c[reg & 31u];
    switch (reg & 31u) {
    case RT + 4: case LLM + 4: case LCM + 4: case H: case DQA: case ZSF3: case ZSF4:
        return (uint32_t)s16(v);        /* 16-bit registers; H too, although unsigned */
    default: return v;
    }
}

void ps1_gte_write_control(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    if ((reg & 31u) == FLAG) {
        val &= 0x7FFFF000u;
        if (val & FLAG_ERROR) val |= 0x80000000u;
    }
    ctx->cop2c[reg & 31u] = val;
}
