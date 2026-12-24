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

/* The main executable is the only part of RAM that has recompiled code. */
static inline int in_main_exe(uint32_t addr) {
    uint32_t p = addr & 0x1FFFFFFFu;
    /* hand-written polygon renderer: callees jump back into the caller's loop */
    if (p >= 0x00041BF4u && p < 0x00045BD4u) return 0;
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

/* Main RAM has no side effects: nearly every access of the polygon renderer goes there,
 * and it is worth skipping the general path. */
static inline uint8_t *in_ram(uint8_t* rdram, uint32_t addr) {
    const uint32_t p = addr & 0x1FFFFFFFu;
    return p < 0x00200000u ? rdram + p : NULL;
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
    if (ps1_racers_on && !(r[rs] & 0xFFFFu)) ea = ps1_racers_moved(ea);     /* after a LUI: an absolute address */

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
    case 0x20: r[rt] = (uint32_t)(int32_t)(int8_t)ps1_mem_read8(NULL, ea); break;
    case 0x21: r[rt] = (uint32_t)(int32_t)(int16_t)read16(rdram, ea); break;
    case 0x22: r[rt] = load_left(r[rt], ea); break;
    case 0x23: r[rt] = read32(rdram, ea); if (ps1_subpixel_on) ps1_subpixel_load(rt, ea, r[rt]); break;
    case 0x24: r[rt] = ps1_mem_read8(NULL, ea); break;
    case 0x25: r[rt] = read16(rdram, ea); break;
    case 0x26: r[rt] = load_right(r[rt], ea); break;
    case 0x28: ps1_mem_write8(NULL, ea, (uint8_t)r[rt]); break;
    case 0x29: ps1_mem_write16(NULL, ea, (uint16_t)r[rt]); break;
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
