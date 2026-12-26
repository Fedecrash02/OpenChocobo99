#include "mips_interp.h"
#include "ps1_runtime.h"
#include "ps1_hw.h"
#include "ps1_subpixel.h"
#include "ps1_racers.h"
#include <stdio.h>
#include <stdlib.h>

/* Return address planted in $ra so that the outermost return is unambiguous. */
#define SENTINEL_RA 0xFFFFFFFCu

/* Average cost of one instruction executed from cached RAM. */
#define CYCLES_PER_INSTR 2u

extern void recomp_dispatch_c(uint8_t* rdram, recomp_context_t* ctx, uint32_t target);

#define RENDERER      0x00041BF4u
#define RENDERER_SIZE (0x00045BD4u - RENDERER)

/* The main executable is the only part of RAM that has recompiled code. */
static inline int in_main_exe(uint32_t addr) {
    uint32_t p = addr & 0x1FFFFFFFu;
    /* hand-written polygon renderer: callees jump back into the caller's loop */
    if (p - RENDERER < RENDERER_SIZE) return 0;
    return p < 0x0007B000u;
}

static int trace_enabled(void) {
    static int v = -1;
    if (v < 0) { const char* e = getenv("PS1_INTERP_TRACE"); v = e && e[0] && e[0] != '0'; }
    return v;
}

static uint32_t load_left(uint32_t rt, uint32_t addr) {
    uint32_t w = ps1_mem_read32(NULL, addr & ~3u), s = (addr & 3u) * 8u;
    return s == 24u ? w : (w << (24u - s)) | (rt & (0x00FFFFFFu >> s));
}
static uint32_t load_right(uint32_t rt, uint32_t addr) {
    uint32_t w = ps1_mem_read32(NULL, addr & ~3u), s = (addr & 3u) * 8u;
    return s == 0u ? w : (w >> s) | (rt & (0xFFFFFF00u << (24u - s)));
}
static void store_left(uint32_t rt, uint32_t addr) {
    uint32_t a = addr & ~3u, s = (addr & 3u) * 8u, w = ps1_mem_read32(NULL, a);
    ps1_mem_write32(NULL, a, s == 24u ? rt : (rt >> (24u - s)) | (w & (0xFFFFFF00u << s)));
}
static void store_right(uint32_t rt, uint32_t addr) {
    uint32_t a = addr & ~3u, s = (addr & 3u) * 8u, w = ps1_mem_read32(NULL, a);
    ps1_mem_write32(NULL, a, s == 0u ? rt : (rt << s) | (w & (0x00FFFFFFu >> (24u - s))));
}

/* Main RAM, the scratchpad and the expansion follow each other in the memory of the host and
 * have no side effects: nearly every access of the polygon renderer goes there, and it is
 * worth skipping the general path. */
static inline uint8_t *in_ram(uint8_t* rdram, uint32_t addr) {
    const uint32_t p = addr & 0x1FFFFFFFu;
    if (p < 0x00200000u) return rdram + p;
    if (p - 0x1F800000u < 0x400u) return rdram + 0x00200000u + (p - 0x1F800000u);
    if (p - PS1_EXPANSION < PS1_EXPANSION_SIZE) return rdram + PS1_GUEST_MEMORY_SIZE + (p - PS1_EXPANSION);
    return NULL;
}
static inline uint8_t read8(uint8_t* rdram, uint32_t addr) {
    const uint8_t *m = in_ram(rdram, addr);
    return m ? *m : ps1_mem_read8(NULL, addr);
}
static inline uint32_t read32(uint8_t* rdram, uint32_t addr) {
    const uint8_t *m = in_ram(rdram, addr);
    return m ? *(const uint32_t *)m : ps1_mem_read32(NULL, addr);
}
static inline uint16_t read16(uint8_t* rdram, uint32_t addr) {
    const uint8_t *m = in_ram(rdram, addr);
    return m ? *(const uint16_t *)m : ps1_mem_read16(NULL, addr);
}
static inline void write32(uint8_t* rdram, uint32_t addr, uint32_t v) {
    uint8_t *m = in_ram(rdram, addr);
    if (m) *(uint32_t *)m = v; else ps1_mem_write32(NULL, addr, v);
}
static inline void write16(uint8_t* rdram, uint32_t addr, uint16_t v) {
    uint8_t *m = in_ram(rdram, addr);
    if (m) *(uint16_t *)m = v; else ps1_mem_write16(NULL, addr, v);
}
static inline void write8(uint8_t* rdram, uint32_t addr, uint8_t v) {
    uint8_t *m = in_ram(rdram, addr);
    if (m) *m = v; else ps1_mem_write8(NULL, addr, v);
}

/* Executes one instruction that does not change control flow. Returns 0 if the
 * opcode is not implemented. Also used for branch delay slots. */
static inline __attribute__((always_inline)) int exec_plain(uint8_t* rdram, recomp_context_t* ctx, const uint32_t in)
{
    uint32_t* const r = ctx->r;
    const uint32_t rs = (in >> 21) & 31u, rt = (in >> 16) & 31u, rd = (in >> 11) & 31u;
    const uint32_t sa = (in >> 6) & 31u;
    const uint32_t uimm = in & 0xFFFFu;
    const uint32_t simm = (uint32_t)(int32_t)(int16_t)uimm;
    uint32_t ea = r[rs] + simm;
    if (ps1_racers_on && !(r[rs] & 0xFFFFu) && ps1_racers_maybe_moved(ea)) ea = ps1_racers_moved(ea);     /* after a LUI: an absolute address */

    switch (in >> 26) {
    case 0x00:
        switch (in & 63u) {
        case 0x00: r[rd] = r[rt] << sa; break;                                  /* SLL */
        case 0x02: r[rd] = r[rt] >> sa; break;                                  /* SRL */
        case 0x03: r[rd] = (uint32_t)((int32_t)r[rt] >> sa); break;             /* SRA */
        case 0x04:                                                              /* SLLV */
            /* A sound carries 4 or 8 << 4 * racer: those of the last two would pass for the players'. */
            r[rd] = ps1_racers_on && (r[rt] == 4u || r[rt] == 8u) && (r[rs] == 32u || r[rs] == 36u) ? 0x80000000u : r[rt] << (r[rs] & 31u);
            break;
        case 0x06: r[rd] = r[rt] >> (r[rs] & 31u); break;                       /* SRLV */
        case 0x07: r[rd] = (uint32_t)((int32_t)r[rt] >> (r[rs] & 31u)); break;  /* SRAV */
        case 0x0C:                                                              /* SYSCALL */
            if (r[4] == 1u) { r[2] = 1u; ctx->cop0[12] &= ~0x404u; }
            else if (r[4] == 2u) ctx->cop0[12] |= 0x404u;
            break;
        case 0x0D: break;                                                       /* BREAK */
        case 0x10: r[rd] = ctx->hi; break;                                      /* MFHI */
        case 0x11: ctx->hi = r[rs]; break;                                      /* MTHI */
        case 0x12: r[rd] = ctx->lo; break;                                      /* MFLO */
        case 0x13: ctx->lo = r[rs]; break;                                      /* MTLO */
        case 0x18: { int64_t p = (int64_t)(int32_t)r[rs] * (int32_t)r[rt];      /* MULT */
                     ctx->lo = (uint32_t)p; ctx->hi = (uint32_t)((uint64_t)p >> 32); break; }
        case 0x19: { uint64_t p = (uint64_t)r[rs] * r[rt];                      /* MULTU */
                     ctx->lo = (uint32_t)p; ctx->hi = (uint32_t)(p >> 32); break; }
        case 0x1A: {                                                            /* DIV */
            const int32_t n = (int32_t)r[rs], d = (int32_t)r[rt];
            if (d == 0) { ctx->lo = n >= 0 ? 0xFFFFFFFFu : 1u; ctx->hi = (uint32_t)n; }
            else if (n == INT32_MIN && d == -1) { ctx->lo = (uint32_t)n; ctx->hi = 0; }
            else { ctx->lo = (uint32_t)(n / d); ctx->hi = (uint32_t)(n % d); }
            break; }
        case 0x1B:                                                              /* DIVU */
            if (r[rt] == 0) { ctx->lo = 0xFFFFFFFFu; ctx->hi = r[rs]; }
            else { const uint32_t n = r[rs], d = r[rt]; ctx->lo = n / d; ctx->hi = n % d; }
            break;
        case 0x20: case 0x21: r[rd] = r[rs] + r[rt]; break;                     /* ADD(U) */
        case 0x22: case 0x23: r[rd] = r[rs] - r[rt]; break;                     /* SUB(U) */
        case 0x24: r[rd] = r[rs] & r[rt]; break;
        case 0x25: r[rd] = r[rs] | r[rt]; break;
        case 0x26: r[rd] = r[rs] ^ r[rt]; break;
        case 0x27: r[rd] = ~(r[rs] | r[rt]); break;
        case 0x2A: r[rd] = (int32_t)r[rs] < (int32_t)r[rt]; break;              /* SLT */
        case 0x2B: r[rd] = r[rs] < r[rt]; break;                                /* SLTU */
        default: return 0;
        }
        break;
    case 0x08: case 0x09: r[rt] = ea; break;
    case 0x0A: r[rt] = (int32_t)r[rs] < (int32_t)simm; break;
    case 0x0B: r[rt] = r[rs] < simm; break;
    case 0x0C: r[rt] = r[rs] & uimm; break;
    case 0x0D: r[rt] = r[rs] | uimm; break;
    case 0x0E: r[rt] = r[rs] ^ uimm; break;
    case 0x0F: r[rt] = uimm << 16; break;
    case 0x10:                                          /* COP0 */
        if (rs == 0) r[rt] = ctx->cop0[rd];
        else if (rs == 4) ctx->cop0[rd] = r[rt];
        break;
    case 0x12: {                                        /* COP2 (GTE) */
        ps1_cpu_context_t* const cpu = (ps1_cpu_context_t*)ctx;
        if (rs & 0x10u) ps1_gte_command(cpu, in);
        else if (rs == 0) { r[rt] = ps1_gte_read_data(cpu, (uint8_t)rd); if (ps1_subpixel_on) ps1_subpixel_from_gte(rt, rd, r[rt]); }
        else if (rs == 2) r[rt] = ps1_gte_read_control(cpu, (uint8_t)rd);
        else if (rs == 4) { ps1_gte_write_data(cpu, (uint8_t)rd, r[rt]); if (ps1_subpixel_on) ps1_subpixel_to_gte(rt, rd, r[rt]); }
        else if (rs == 6) ps1_gte_write_control(cpu, (uint8_t)rd, r[rt]);
        break;
    }
    case 0x20: r[rt] = (uint32_t)(int32_t)(int8_t)read8(rdram, ea); break;
    case 0x21: r[rt] = (uint32_t)(int32_t)(int16_t)read16(rdram, ea); break;
    case 0x22: r[rt] = load_left(r[rt], ea); break;
    case 0x23: r[rt] = read32(rdram, ea); if (ps1_subpixel_on) ps1_subpixel_load(rt, ea, r[rt]); break;
    case 0x24: r[rt] = read8(rdram, ea); break;
    case 0x25: r[rt] = read16(rdram, ea); break;
    case 0x26: r[rt] = load_right(r[rt], ea); break;
    case 0x28: write8(rdram, ea, (uint8_t)r[rt]); break;
    case 0x29: write16(rdram, ea, (uint16_t)r[rt]); break;
    case 0x2A: store_left(r[rt], ea); break;
    case 0x2B: write32(rdram, ea, r[rt]); if (ps1_subpixel_on) ps1_subpixel_store(rt, ea, r[rt]); break;
    case 0x2E: store_right(r[rt], ea); break;
    case 0x32: ps1_gte_write_data((ps1_cpu_context_t*)ctx, (uint8_t)rt, read32(rdram, ea)); break;
    case 0x3A: {
        const uint32_t v = ps1_gte_read_data((ps1_cpu_context_t*)ctx, (uint8_t)rt);
        write32(rdram, ea, v);
        if (ps1_subpixel_on) ps1_subpixel_store_gte(rt, ea, v);
        break;
    }
    default: return 0;
    }
    r[0] = 0;
    return 1;
}

static inline int is_branch(uint32_t in) {
    const uint32_t op = in >> 26;
    return (op >= 1u && op <= 7u) || (op == 0u && (in & 0x3Eu) == 0x08u);
}

/* ---------------------------------------------------------------- renderer -- */

/* The polygon renderer is most of what is interpreted, hundreds of thousands of instructions
 * per image: here they are decoded once. The rest goes through exec_plain(), as above. */
enum { K_GENERIC, K_NOP, K_SLL, K_SRL, K_SRA, K_ADDU, K_SUBU, K_AND, K_OR, K_XOR, K_NOR, K_SLT, K_SLTU,
       K_ADDIU, K_SLTI, K_SLTIU, K_ANDI, K_ORI, K_XORI, K_LUI, K_LB, K_LH, K_LW, K_LBU, K_LHU, K_SB, K_SH, K_SW,
       K_GTE, K_MFC2, K_MTC2, K_CTC2, K_LWC2, K_SWC2,
       K_BLTZ, K_BGEZ, K_BEQ, K_BNE, K_BLEZ, K_BGTZ, K_J, K_JR, K_LEAVE };

typedef struct { uint32_t in, imm; uint8_t kind, rs, rt, rd; } decoded_t;   /* imm: operand, or index of the target */

static uint8_t kind_of(uint32_t in) {
    static const uint8_t SPECIAL[64] = { [0x00] = K_SLL, [0x02] = K_SRL, [0x03] = K_SRA, [0x08] = K_JR, [0x20] = K_ADDU, [0x21] = K_ADDU,
        [0x22] = K_SUBU, [0x23] = K_SUBU, [0x24] = K_AND, [0x25] = K_OR, [0x26] = K_XOR, [0x27] = K_NOR, [0x2A] = K_SLT, [0x2B] = K_SLTU };
    static const uint8_t OTHER[64] = { [0x02] = K_J, [0x04] = K_BEQ, [0x05] = K_BNE, [0x06] = K_BLEZ, [0x07] = K_BGTZ, [0x08] = K_ADDIU,
        [0x09] = K_ADDIU, [0x0A] = K_SLTI, [0x0B] = K_SLTIU, [0x0C] = K_ANDI, [0x0D] = K_ORI, [0x0E] = K_XORI, [0x0F] = K_LUI,
        [0x20] = K_LB, [0x21] = K_LH, [0x23] = K_LW, [0x24] = K_LBU, [0x25] = K_LHU, [0x28] = K_SB, [0x29] = K_SH, [0x2B] = K_SW,
        [0x32] = K_LWC2, [0x3A] = K_SWC2 };
    const uint32_t op = in >> 26, rs = (in >> 21) & 31u, rt = (in >> 16) & 31u, rd = (in >> 11) & 31u;
    if (in == 0) return K_NOP;
    if (op == 0x00) {
        const uint8_t k = SPECIAL[in & 63u];
        return k == K_GENERIC && is_branch(in) ? K_LEAVE : k != K_JR && rd == 0 ? K_GENERIC : k;
    }
    if (op == 0x01) return rt == 0 ? K_BLTZ : rt == 1u ? K_BGEZ : K_LEAVE;
    if (op == 0x03) return K_LEAVE;
    if (op == 0x12) return rs & 0x10u ? K_GTE : rs == 0 && rt ? K_MFC2 : rs == 4u ? K_MTC2 : rs == 6u ? K_CTC2 : K_GENERIC;
    return rt == 0 && ((op >= 0x08 && op <= 0x0F) || (op >= 0x20 && op <= 0x26)) ? K_GENERIC : OTHER[op];
}

static void decode(decoded_t *d, uint32_t index, uint32_t in) {
    d->in = in;
    d->kind = kind_of(in);
    d->rs = (in >> 21) & 31u;
    d->rt = (in >> 16) & 31u;
    d->rd = (in >> 11) & 31u;
    d->imm = (uint32_t)(int32_t)(int16_t)in;
    if (d->kind >= K_SLL && d->kind <= K_SRA) d->imm = (in >> 6) & 31u;
    if (d->kind >= K_ANDI && d->kind <= K_XORI) d->imm = in & 0xFFFFu;
    if (d->kind == K_LUI) d->imm = in << 16;
    if (d->kind >= K_BLTZ && d->kind <= K_BGTZ) d->imm = index + 1u + d->imm;
    if (d->kind == K_J) d->imm = ((in & 0x01FFFFFFu) - RENDERER / 4u);          /* in units of words */
}

/* Runs from pc until a jump that goes elsewhere, or that calls a function, and returns its
 * address without executing it. */
static uint32_t run_renderer(uint8_t* rdram, recomp_context_t* ctx, uint32_t pc, uint32_t *pending) {
    static decoded_t cache[RENDERER_SIZE / 4u];
    const uint32_t *const code = (const uint32_t *)(rdram + RENDERER);
    const uint32_t segment = pc & 0xE0000000u;
    uint32_t *const r = ctx->r;
    ps1_cpu_context_t *const cpu = (ps1_cpu_context_t *)ctx;
    uint32_t i = ((pc & 0x1FFFFFFFu) - RENDERER) / 4u, done = *pending, to;
    int taken;

    static uint32_t runs = 0;
    if ((++runs & 7u) == 0) ps1_gpu_present_in_time();
    for (; i < RENDERER_SIZE / 4u - 1u; i++) {
        decoded_t *const d = &cache[i];
        if (d->in != code[i] || !d->in) decode(d, i, code[i]);
        const uint32_t s = r[d->rs], t = r[d->rt], imm = d->imm;
        #define ADDRESS() uint32_t ea = s + imm; \
            if (ps1_racers_maybe_moved(ea) && ps1_racers_on && !(s & 0xFFFFu)) ea = ps1_racers_moved(ea)
        switch (d->kind) {
        case K_NOP: break;
        case K_SLL: r[d->rd] = t << imm; break;
        case K_SRL: r[d->rd] = t >> imm; break;
        case K_SRA: r[d->rd] = (uint32_t)((int32_t)t >> imm); break;
        case K_ADDU: r[d->rd] = s + t; break;
        case K_SUBU: r[d->rd] = s - t; break;
        case K_AND: r[d->rd] = s & t; break;
        case K_OR: r[d->rd] = s | t; break;
        case K_XOR: r[d->rd] = s ^ t; break;
        case K_NOR: r[d->rd] = ~(s | t); break;
        case K_SLT: r[d->rd] = (int32_t)s < (int32_t)t; break;
        case K_SLTU: r[d->rd] = s < t; break;
        case K_ADDIU: { ADDRESS(); r[d->rt] = ea; break; }
        case K_SLTI: r[d->rt] = (int32_t)s < (int32_t)imm; break;
        case K_SLTIU: r[d->rt] = s < imm; break;
        case K_ANDI: r[d->rt] = s & imm; break;
        case K_ORI: r[d->rt] = s | imm; break;
        case K_XORI: r[d->rt] = s ^ imm; break;
        case K_LUI: r[d->rt] = imm; break;
        case K_LB: { ADDRESS(); r[d->rt] = (uint32_t)(int32_t)(int8_t)read8(rdram, ea); break; }
        case K_LH: { ADDRESS(); r[d->rt] = (uint32_t)(int32_t)(int16_t)read16(rdram, ea); break; }
        case K_LW: { ADDRESS(); r[d->rt] = read32(rdram, ea); if (ps1_subpixel_on) ps1_subpixel_load(d->rt, ea, r[d->rt]); break; }
        case K_LBU: { ADDRESS(); r[d->rt] = read8(rdram, ea); break; }
        case K_LHU: { ADDRESS(); r[d->rt] = read16(rdram, ea); break; }
        case K_SB: { ADDRESS(); write8(rdram, ea, (uint8_t)t); break; }
        case K_SH: { ADDRESS(); write16(rdram, ea, (uint16_t)t); break; }
        case K_SW: { ADDRESS(); write32(rdram, ea, t); if (ps1_subpixel_on) ps1_subpixel_store(d->rt, ea, t); break; }
        case K_GTE: ps1_gte_command(cpu, d->in); break;
        case K_MFC2: r[d->rt] = ps1_gte_read_data(cpu, d->rd); if (ps1_subpixel_on) ps1_subpixel_from_gte(d->rt, d->rd, r[d->rt]); break;
        case K_MTC2: ps1_gte_write_data(cpu, d->rd, t); if (ps1_subpixel_on) ps1_subpixel_to_gte(d->rt, d->rd, t); break;
        case K_CTC2: ps1_gte_write_control(cpu, d->rd, t); break;
        case K_LWC2: { ADDRESS(); ps1_gte_write_data(cpu, d->rt, read32(rdram, ea)); break; }
        case K_SWC2: {
            ADDRESS();
            const uint32_t v = ps1_gte_read_data(cpu, d->rt);
            write32(rdram, ea, v);
            if (ps1_subpixel_on) ps1_subpixel_store_gte(d->rt, ea, v);
            break;
        }
        case K_BLTZ: taken = (int32_t)s < 0; goto branch;
        case K_BGEZ: taken = (int32_t)s >= 0; goto branch;
        case K_BEQ: taken = s == t; goto branch;
        case K_BNE: taken = s != t; goto branch;
        case K_BLEZ: taken = (int32_t)s <= 0; goto branch;
        case K_BGTZ: taken = (int32_t)s > 0; goto branch;
        case K_J: taken = 1; goto branch;
        case K_JR:
            if (((s & 0x1FFFFFFFu) - RENDERER) >= RENDERER_SIZE || (s & 0xE0000003u) != segment) goto leave;
            to = ((s & 0x1FFFFFFFu) - RENDERER) / 4u;
            taken = 1;
            goto slot;
        case K_LEAVE: goto leave;
        default: if (!exec_plain(rdram, ctx, d->in)) goto leave; break;
        }
        #undef ADDRESS
        done++;
        continue;

    branch:
        to = d->imm;
        if (taken && to >= RENDERER_SIZE / 4u) goto leave;
    slot:
        if (is_branch(code[i + 1u])) goto leave;
        if (code[i + 1u] && !exec_plain(rdram, ctx, code[i + 1u])) goto leave;
        done += 2u;
        if (taken) {
            ps1_guest_tick(done * CYCLES_PER_INSTR);
            done = 0;
            i = to - 1u;
        } else i++;
    }
leave:
    *pending = done;
    return segment | (RENDERER + i * 4u);
}

void ps1_interp_call(uint8_t* rdram, void* ctx_, uint32_t entry_pc)
{
    recomp_context_t* ctx = (recomp_context_t*)ctx_;
    uint32_t* const r = ctx->r;
    const uint32_t caller_ra = r[31];
    uint32_t pc = entry_pc;
    uint32_t pending = 0;               /* instructions not yet charged to the clock */

    r[31] = SENTINEL_RA;
    if (trace_enabled()) printf("[INTERP] enter %08X sp=%08X ra=%08X\n", pc, r[29], caller_ra);

    for (;;) {
        if ((pc & 0x1FFFFFFFu) - RENDERER < RENDERER_SIZE) pc = run_renderer(rdram, ctx, pc, &pending);
        const uint32_t phys = pc & 0x1FFFFFFFu;
        if (phys >= 0x001FFFFCu) {
            printf("[INTERP] FATAL: pc=%08X outside RAM (entry %08X)\n", pc, entry_pc);
            break;
        }
        const uint32_t in = *(const uint32_t*)(rdram + phys);
        pending++;

        if (!is_branch(in)) {
            if (!exec_plain(rdram, ctx, in)) goto illegal;
            pc += 4u;
            continue;
        }

        /* Branch or jump: resolve condition, target and link from the state
         * before the delay slot, then execute the slot, then transfer. */
        const uint32_t rs = (in >> 21) & 31u, rt = (in >> 16) & 31u;
        const uint32_t link = pc + 8u;
        uint32_t target = pc + 4u + ((uint32_t)(int32_t)(int16_t)in << 2);
        int taken = 1, is_call = 0;
        switch (in >> 26) {
        case 0x00:                                                  /* JR / JALR */
            target = r[rs];
            if (in & 1u) { r[(in >> 11) & 31u] = link; is_call = 1; }
            break;
        case 0x01:                                                  /* BLTZ/BGEZ(AL) */
            taken = ((int32_t)r[rs] < 0) != (int)(rt & 1u);
            if ((rt & 0x1Eu) == 0x10u) { r[31] = link; is_call = 1; }
            break;
        case 0x03: r[31] = link; is_call = 1;                       /* JAL */
            /* fall through */
        case 0x02: target = ((pc + 4u) & 0xF0000000u) | ((in & 0x03FFFFFFu) << 2); break;
        case 0x04: taken = r[rs] == r[rt]; break;
        case 0x05: taken = r[rs] != r[rt]; break;
        case 0x06: taken = (int32_t)r[rs] <= 0; break;
        default:   taken = (int32_t)r[rs] > 0; break;
        }
        r[0] = 0;

        const uint32_t slot = *(const uint32_t*)(rdram + phys + 4u);
        pending++;
        if (is_branch(slot) || !exec_plain(rdram, ctx, slot)) goto illegal;
        if (!taken) { pc = link; continue; }

        ps1_guest_tick(pending * CYCLES_PER_INSTR);
        pending = 0;

        if (target == SENTINEL_RA) break;
        const uint32_t tp = target & 0x1FFFFFFFu;
        if (tp == 0xA0u || tp == 0xB0u || tp == 0xC0u) {            /* BIOS call vectors */
            recomp_dispatch_c(rdram, ctx, target);
            if (!is_call && r[31] == SENTINEL_RA) break;
            pc = is_call ? link : r[31];
        } else if (is_call && (in_main_exe(target) || in_main_exe(pc))) {
            /* Recompiled callee, or a call out of the main executable. */
            recomp_dispatch_c(rdram, ctx, target);
            if (ps1_return_from_exception_pending()) break;
            pc = link;
        } else if ((in & 0xFFE0003Fu) == 0x03E00008u && in_main_exe(target)) {
            /* jr $ra to a call site of recompiled code. Happens when a recompiled
             * function jumped here from its middle (an unresolved jump table):
             * its frame holds the real return address, not the sentinel. */
            break;
        } else {
            pc = target;
        }
        continue;

    illegal:
        printf("[INTERP] FATAL: unsupported instruction %08X at %08X (entry %08X)\n", in, pc, entry_pc);
        break;
    }

    r[31] = caller_ra;
}
