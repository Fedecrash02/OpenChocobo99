// Derived from ps1-recomp (https://github.com/PS1Recomp/ps1-recomp), Copyright (C) 2026
// Italo Dell Areti, GPL-3.0. Modified for OpenChocobo99.
//
// C++ wrapper headers for ps1-recomp runtime expectations
// These provide the C++ classes/methods that recompiled_out.cpp expects

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "ps1_runtime.h"

// Forward declare
namespace ps1 {
class Memory;
namespace bios { class Bios; }

// COP0 register indices (MIPS32)
namespace cop0 {
    constexpr uint8_t INDEX       = 0;
    constexpr uint8_t RANDOM      = 1;
    constexpr uint8_t ENTRYLO0    = 2;
    constexpr uint8_t ENTRYLO1    = 3;
    constexpr uint8_t CONTEXT     = 4;
    constexpr uint8_t PAGEMASK    = 5;
    constexpr uint8_t WIRED       = 6;
    constexpr uint8_t BADVADDR    = 8;
    constexpr uint8_t COUNT       = 9;
    constexpr uint8_t ENTRYHI     = 10;
    constexpr uint8_t COMPARE     = 11;
    constexpr uint8_t STATUS      = 12;  // SR
    constexpr uint8_t CAUSE       = 13;
    constexpr uint8_t EPC         = 14;
    constexpr uint8_t PRID        = 15;
    constexpr uint8_t CONFIG      = 16;
    constexpr uint8_t LLADDR      = 17;
    constexpr uint8_t WATCHLO     = 18;
    constexpr uint8_t WATCHHI     = 19;
    constexpr uint8_t XCONTEXT    = 20;
    constexpr uint8_t FRAMEMASK   = 22;
    constexpr uint8_t DIAGNOSTIC  = 23;
    constexpr uint8_t PERFORMANCE = 25;
    constexpr uint8_t ECC         = 26;
    constexpr uint8_t CACHEERR    = 27;
    constexpr uint8_t TAGLO       = 28;
    constexpr uint8_t TAGHI       = 29;
    constexpr uint8_t ERROREPC    = 30;
    constexpr uint8_t DESAVE      = 31;
} // namespace cop0

// Aliases for recompiled code
constexpr uint8_t COP0_SR = cop0::STATUS;

} // namespace ps1

// ===== BIOS Class (must be defined before recomp_context) =====
// Forward declare the C helper
extern "C" void ps1_vblank_tick_if_due(void);

namespace ps1 {
namespace bios {

class Bios {
public:
    // BIOS HLE functions will be called via psyq_hle
    Bios() = default;
    ~Bios() = default;

    void drainPendingCallbacks() {
        // Called from recompiled code to process VBlank/CD callbacks.
        // Delegate to the C runtime's VBlank tick helper which advances
        // virtual frames, fires VBlank IRQ, and invokes cb0(VBlank).
        ps1_vblank_tick_if_due();
    }

    // BIOS entry point handlers (A0=0xA0, B0=0xB0, C0=0xC0)
    void executeA0() { /* SysEnterCriticalSection */ }
    void executeB0() { /* SysExitCriticalSection */ }
    void executeC0() { /* SysCallHandler */ }
};

} // namespace bios
} // namespace ps1

// ===== recomp_context Definition =====
// Must match PS1Recomp's cpu_context.h exactly
struct recomp_context : public ps1_cpu_context_t {
    ps1::Memory *mem;
    ps1::bios::Bios *bios;
};

// Declare C functions for C++ use
extern "C" {
    uint8_t* ps1_rdram(void);
}

// ===== MACRO IMPLEMENTATIONS =====
// The recompiled code uses these as macros that take (ctx, addr) where ctx is recomp_context*

inline uint8_t MEM_READ8(recomp_context* ctx, uint32_t addr) {
    return ps1_mem_read8(nullptr, addr);
}

inline uint16_t MEM_READ16(recomp_context* ctx, uint32_t addr) {
    return ps1_mem_read16(nullptr, addr);
}

inline uint32_t MEM_READ32(recomp_context* ctx, uint32_t addr) {
    return ps1_mem_read32(nullptr, addr);
}

inline void MEM_WRITE8(recomp_context* ctx, uint32_t addr, uint8_t val) {
    ps1_mem_write8(nullptr, addr, val);
}

inline void MEM_WRITE16(recomp_context* ctx, uint32_t addr, uint16_t val) {
    ps1_mem_write16(nullptr, addr, val);
}

inline void MEM_WRITE32(recomp_context* ctx, uint32_t addr, uint32_t val) {
    ps1_mem_write32(nullptr, addr, val);
}

// Indirect call macro - use global RDRAM
// Cast to recomp_context_t* (C layout) since recomp_context extends ps1_cpu_context_t
inline void CALL_INDIRECT_AT(recomp_context* ctx, uint32_t addr, uint32_t return_addr) {
    (void)return_addr;
    recomp_dispatch(ps1_rdram(), reinterpret_cast<recomp_context_t*>(ctx), addr);
}

// SYSCALL macro for C++ context (recomp_context*)
inline void SYSCALL(recomp_context* ctx) {
    // EnterCriticalSection (a0=1) / ExitCriticalSection (a0=2)
    if (ctx->r[4] == 1) {  // EnterCritical
        ctx->r[2] = ctx->cop0[12] & 0x404;  // COP0_SR
        ctx->cop0[12] &= ~0x404u;
    } else if (ctx->r[4] == 2) {  // ExitCritical
        ctx->cop0[12] |= 0x404u;
    }
}

// SYSCALL overload for ps1_cpu_context_t* (CPUContext)
inline void SYSCALL(ps1_cpu_context_t* ctx) {
    if (ctx->r[4] == 1) {  // EnterCritical
        ctx->r[2] = ctx->cop0[12] & 0x404;  // COP0_SR
        ctx->cop0[12] &= ~0x404u;
    } else if (ctx->r[4] == 2) {  // ExitCritical
        ctx->cop0[12] |= 0x404u;
    }
}

// ===== GTE Class =====
namespace ps1 {

// CPU Context type alias - must be in ps1 namespace for ps1::CPUContext
using CPUContext = ps1_cpu_context_t;

class GTE {
public:
    static inline uint32_t readData(ps1_cpu_context_t *ctx, uint8_t reg) {
        return ps1_GTE_readData(ctx, reg);
    }
    static inline void writeData(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
        ps1_GTE_writeData(ctx, reg, val);
    }
    static inline uint32_t readControl(ps1_cpu_context_t *ctx, uint8_t reg) {
        return ps1_GTE_readControl(ctx, reg);
    }
    static inline void writeControl(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
        ps1_GTE_writeControl(ctx, reg, val);
    }

    // GTE commands: rebuild the instruction word and run it
    static inline void command(ps1_cpu_context_t *ctx, uint32_t op, bool sf, bool lm) {
        ps1_gte_command(ctx, op | (uint32_t)sf << 19 | (uint32_t)lm << 10);
    }
    static void RTPS(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x01, sf, lm); }
    static void NCLIP(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x06, sf, lm); }
    static void OP(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x0C, sf, lm); }
    static void DPCS(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x10, sf, lm); }
    static void INTPL(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x11, sf, lm); }
    static void MVMVA(ps1_cpu_context_t *ctx, uint8_t mx, uint8_t mv, uint8_t tv, bool sf, bool lm) {
        command(ctx, 0x12u | (uint32_t)mx << 17 | (uint32_t)mv << 15 | (uint32_t)tv << 13, sf, lm);
    }
    static void NCDS(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x13, sf, lm); }
    static void CDP(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x14, sf, lm); }
    static void NCDT(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x16, sf, lm); }
    static void NCCS(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x1B, sf, lm); }
    static void CC(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x1C, sf, lm); }
    static void NCS(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x1E, sf, lm); }
    static void NCT(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x20, sf, lm); }
    static void SQR(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x28, sf, lm); }
    static void DCPL(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x29, sf, lm); }
    static void DPCT(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x2A, sf, lm); }
    static void AVSZ3(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x2D, sf, lm); }
    static void AVSZ4(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x2E, sf, lm); }
    static void RTPT(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x30, sf, lm); }
    static void GPF(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x3D, sf, lm); }
    static void GPL(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x3E, sf, lm); }
    static void NCCT(ps1_cpu_context_t *ctx, bool sf, bool lm) { command(ctx, 0x3F, sf, lm); }
};

} // namespace ps1

// ===== Memory Class (C++ wrapper) =====
namespace ps1 {

class Memory {
public:
    // These delegate to our C runtime using global memory
    uint8_t read8(uint32_t addr) {
        return ps1_mem_read8(ps1_get_global_memory(), addr);
    }
    
    uint16_t read16(uint32_t addr) {
        return ps1_mem_read16(ps1_get_global_memory(), addr);
    }
    
    uint32_t read32(uint32_t addr) {
        return ps1_mem_read32(ps1_get_global_memory(), addr);
    }
    
    void write8(uint32_t addr, uint8_t val) {
        ps1_mem_write8(ps1_get_global_memory(), addr, val);
    }
    
    void write16(uint32_t addr, uint16_t val) {
        ps1_mem_write16(ps1_get_global_memory(), addr, val);
    }
    
    void write32(uint32_t addr, uint32_t val) {
        ps1_mem_write32(ps1_get_global_memory(), addr, val);
    }
};

} // namespace ps1

// ===== PsyQ HLE =====
namespace ps1 {
namespace psyq {
namespace hle {

// HLE function stubs - these will call our C implementations
void open(CPUContext* ctx);
void close(CPUContext* ctx);
void read(CPUContext* ctx);
void write(CPUContext* ctx);
void lseek(CPUContext* ctx);
void ioctl(CPUContext* ctx);
void exit(CPUContext* ctx);
void getcwd(CPUContext* ctx);
void chdir(CPUContext* ctx);
void mkdir(CPUContext* ctx);
void rmdir(CPUContext* ctx);
void open_dir(CPUContext* ctx);
void read_dir(CPUContext* ctx);
void close_dir(CPUContext* ctx);
void CdRead(CPUContext* ctx);
void CdGetStatus(CPUContext* ctx);
void CdControl(CPUContext* ctx);
void CdSync(CPUContext* ctx);
void CdControlB(CPUContext* ctx);
void CdReady(CPUContext* ctx);
void CdSearchFile(CPUContext* ctx);
void CdReadFile(CPUContext* ctx);
void CdReadSector(CPUContext* ctx);
void CdGetDiskType(CPUContext* ctx);
void CdGetToc(CPUContext* ctx);
void CdReadSubQ(CPUContext* ctx);
void CdPause(CPUContext* ctx);
void CdResume(CPUContext* ctx);
void CdStop(CPUContext* ctx);
void CdInit(CPUContext* ctx);
void CdDiskReady(CPUContext* ctx);
void CdSetMode(CPUContext* ctx);
void CdSetLoc(CPUContext* ctx);
void CdSetFilter(CPUContext* ctx);
void CdSetSeek(CPUContext* ctx);
void CdSetModeB(CPUContext* ctx);
void CdSetLocB(CPUContext* ctx);
void CdSetFilterB(CPUContext* ctx);
void CdSetSeekB(CPUContext* ctx);
void CdGetStatusB(CPUContext* ctx);
void CdSyncB(CPUContext* ctx);
void CdControlB2(CPUContext* ctx);
void PadInit(CPUContext* ctx);
void PadStartCom(CPUContext* ctx);
void PadStopCom(CPUContext* ctx);
void PadRead(CPUContext* ctx);
void PadGetState(CPUContext* ctx);
void GsInitGraph(CPUContext* ctx);
void GsGetTimInfo(CPUContext* ctx);
void GsUploadTim(CPUContext* ctx);

} // namespace hle
} // namespace psyq
} // namespace ps1

// ===== recomp_dispatch forward declaration =====
void recomp_dispatch(uint8_t* rdram, recomp_context* ctx, uint32_t addr);

// ===== RDRAM access =====
inline uint8_t* ps1_rdram() {
    extern uint8_t* g_ps1_rdram;
    return g_ps1_rdram;
}

// ===== INDIRECT_TRACE helpers =====
namespace ps1_dbg {
inline bool indirect_trace_enabled() {
    static const bool v = []() {
        const char *e = std::getenv("PS1_INDIRECT_TRACE");
        return e && std::strcmp(e, "0") != 0 && e[0] != '\0';
    }();
    return v;
}
inline uint32_t indirect_trace_ra_filter() {
    static const uint32_t f = []() {
        const char *e = std::getenv("PS1_INDIRECT_TRACE_RA");
        return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) : 0u;
    }();
    return f;
}
} // namespace ps1_dbg

#define PS1_INDIRECT_TRACE_HOOK(ctx, addr)                                     \
  do {                                                                         \
    if (ps1_dbg::indirect_trace_enabled()) {                                   \
      uint32_t _ra_f = ps1_dbg::indirect_trace_ra_filter();                    \
      if (_ra_f == 0u || _ra_f == (ctx)->r[31]) {                              \
        std::fprintf(stderr, "[INDIRECT] RA=0x%08X -> 0x%08X\n",               \
                     (ctx)->r[31], static_cast<uint32_t>(addr));               \
      }                                                                        \
    }                                                                          \
  } while (0)

inline uint32_t &ps1LastIndirectSite() {
  static uint32_t site = 0;
  return site;
}

#define PS1_SET_INDIRECT_SITE(pc) (ps1LastIndirectSite() = (pc))

#define CALL_INDIRECT_AT(ctx, addr, pc)                                        \
  do {                                                                         \
    PS1_SET_INDIRECT_SITE(pc);                                                 \
    CALL_INDIRECT(ctx, addr);                                                  \
  } while (0)
#define JUMP_INDIRECT_AT(ctx, addr, pc)                                        \
  do {                                                                         \
    PS1_SET_INDIRECT_SITE(pc);                                                 \
    JUMP_INDIRECT(ctx, addr);                                                  \
  } while (0)

#define CALL_INDIRECT(ctx, addr)                                               \
  do {                                                                         \
    PS1_INDIRECT_TRACE_HOOK(ctx, addr);                                        \
    recomp_dispatch(ps1_rdram(), ctx, static_cast<uint32_t>(addr));            \
  } while (0)
#define JUMP_INDIRECT(ctx, addr)                                               \
  do {                                                                         \
    PS1_INDIRECT_TRACE_HOOK(ctx, addr);                                        \
    recomp_dispatch(ps1_rdram(), ctx, static_cast<uint32_t>(addr));            \
    return;                                                                    \
  } while (0)

#define JUMP_INDIRECT_RESUME(ctx, addr)                                        \
  do {                                                                         \
    PS1_INDIRECT_TRACE_HOOK(ctx, addr);                                        \
    recomp_dispatch(ps1_rdram(), ctx, static_cast<uint32_t>(addr));            \
  } while (0)
#define JUMP_INDIRECT_RESUME_AT(ctx, addr, pc)                                 \
  do {                                                                         \
    PS1_SET_INDIRECT_SITE(pc);                                                 \
    JUMP_INDIRECT_RESUME(ctx, addr);                                           \
  } while (0)
#define COP0_RFE(ctx) /* NOP for now */

// ===== Divide helpers =====
inline void DO_DIV(ps1::CPUContext *ctx, uint32_t rs, uint32_t rt) {
  const int32_t n = static_cast<int32_t>(rs), d = static_cast<int32_t>(rt);
  if (d == 0) {
    ctx->lo = n >= 0 ? 0xFFFFFFFFu : 1u;
    ctx->hi = rs;
  } else if (rs == 0x80000000u && d == -1) {
    ctx->lo = 0x80000000u;
    ctx->hi = 0;
  } else {
    ctx->lo = static_cast<uint32_t>(n / d);
    ctx->hi = static_cast<uint32_t>(n % d);
  }
}

inline void DO_DIVU(ps1::CPUContext *ctx, uint32_t rs, uint32_t rt) {
  ctx->lo = rt ? rs / rt : 0xFFFFFFFFu;
  ctx->hi = rt ? rs % rt : rs;
}

// ===== Unaligned Load/Store =====
inline uint32_t DO_LWL(recomp_context *ctx, uint32_t rt, uint32_t addr) {
  uint32_t aligned = addr & ~3u;
  uint32_t word = ctx->mem->read32(aligned);
  uint32_t shift = (addr & 3u);

  switch (shift) {
  case 0: return (rt & 0x00FFFFFF) | (word << 24);
  case 1: return (rt & 0x0000FFFF) | (word << 16);
  case 2: return (rt & 0x000000FF) | (word << 8);
  case 3: return word;
  default: return rt;
  }
}

inline uint32_t DO_LWR(recomp_context *ctx, uint32_t rt, uint32_t addr) {
  uint32_t aligned = addr & ~3u;
  uint32_t word = ctx->mem->read32(aligned);
  uint32_t shift = (addr & 3u);

  switch (shift) {
  case 0: return word;
  case 1: return (rt & 0xFF000000) | (word >> 8);
  case 2: return (rt & 0xFFFF0000) | (word >> 16);
  case 3: return (rt & 0xFFFFFF00) | (word >> 24);
  default: return rt;
  }
}

inline void DO_SWL(recomp_context *ctx, uint32_t rt, uint32_t addr) {
  uint32_t aligned = addr & ~3u;
  uint32_t word = ctx->mem->read32(aligned);
  uint32_t shift = (addr & 3u);

  switch (shift) {
  case 0: word = (word & 0xFFFFFF00) | (rt >> 24); break;
  case 1: word = (word & 0xFFFF0000) | (rt >> 16); break;
  case 2: word = (word & 0xFF000000) | (rt >> 8); break;
  case 3: word = rt; break;
  }
  ctx->mem->write32(aligned, word);
}

inline void DO_SWR(recomp_context *ctx, uint32_t rt, uint32_t addr) {
  uint32_t aligned = addr & ~3u;
  uint32_t word = ctx->mem->read32(aligned);
  uint32_t shift = (addr & 3u);

  switch (shift) {
  case 0: word = rt; break;
  case 1: word = (word & 0x000000FF) | (rt << 8); break;
  case 2: word = (word & 0x0000FFFF) | (rt << 16); break;
  case 3: word = (word & 0x00FFFFFF) | (rt << 24); break;
  }
  ctx->mem->write32(aligned, word);
}

// ===== SYSCALL =====
#define SYSCALL(ctx)                                                           \
  do {                                                                         \
    if ((ctx)->r4 == 1) { /* EnterCritical */                                  \
      (ctx)->r2 = (ctx)->cop0[ps1::COP0_SR] & 0x404;                          \
      (ctx)->cop0[ps1::COP0_SR] &= ~0x404u;                                   \
    } else if ((ctx)->r4 == 2) { /* ExitCritical */                            \
      (ctx)->cop0[ps1::COP0_SR] |= 0x404u;                                    \
    }                                                                          \
  } while (0)

// ===== BREAK =====
// BREAK is used by recompiled code as a yield point (end of frame, VSync wait, etc.)
// We implement it by setting a flag that ps1_runtime_frame checks
extern "C" void ps1_runtime_signal_yield(void);

inline void BREAK(recomp_context* ctx) {
    (void)ctx;
    ps1_runtime_signal_yield();
}

// ===== GTE register access inline helpers =====
inline uint32_t gte_read_data(ps1::CPUContext *ctx, uint8_t reg) {
  return ps1::GTE::readData(ctx, reg);
}

inline void gte_write_data(ps1::CPUContext *ctx, uint8_t reg, uint32_t val) {
  ps1::GTE::writeData(ctx, reg, val);
}

inline uint32_t gte_read_control(ps1::CPUContext *ctx, uint8_t reg) {
  return ctx->cop2c[reg & 0x1F];
}

inline void gte_write_control(ps1::CPUContext *ctx, uint8_t reg, uint32_t val) {
  ctx->cop2c[reg & 0x1F] = val;
}
