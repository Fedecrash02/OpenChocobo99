#ifndef PS1_RUNTIME_H
#define PS1_RUNTIME_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * PS1 CPU Context (matches ps1::CPUContext from ps1Runtime)
 * ============================================================ */
typedef struct ps1_cpu_context {
    // General Purpose Registers (r0 = always zero)
    union {
        uint32_t r[32];
        struct {
            uint32_t r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14,
                     r15, r16, r17, r18, r19, r20, r21, r22, r23, r24, r25, r26, r27, r28,
                     r29, r30, r31;
        };
    };

    // Program Counter
    uint32_t pc;

    // Multiply/Divide result registers
    uint32_t hi;
    uint32_t lo;

    // COP0 -- System Control Coprocessor (16 registers)
    uint32_t cop0[32];

    // COP2 -- GTE (Geometry Transform Engine)
    uint32_t cop2d[32]; // Data registers
    uint32_t cop2c[32]; // Control registers
} ps1_cpu_context_t;

/* Extended context with memory and BIOS pointers
 * IMPORTANT: Must match C++ recomp_context exactly - inherits from CPUContext
 * so registers are directly accessible (ctx->r29, ctx->r31, etc.) */
typedef struct {
    // CPUContext fields (inherited in C++)
    union {
        uint32_t r[32];
        struct {
            uint32_t r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14,
                     r15, r16, r17, r18, r19, r20, r21, r22, r23, r24, r25, r26, r27, r28,
                     r29, r30, r31;
        };
    };
    uint32_t pc;
    uint32_t hi;
    uint32_t lo;
    uint32_t cop0[32];
    uint32_t cop2d[32];
    uint32_t cop2c[32];
        void *mem;
        void *bios;
} recomp_context_t;

/* Global CPU context used by the runtime */
extern recomp_context_t g_ctx;

/* BIOS entry point handlers (A0, B0, C0) */
void ps1_bios_executeA0(recomp_context_t *ctx);
void ps1_bios_executeB0(recomp_context_t *ctx);
void ps1_bios_executeC0(recomp_context_t *ctx);

/* Note: The C++ recomp_context (in ps1_runtime_macros.h) extends this with:
 *     ps1::Memory *mem;
 *     ps1::bios::Bios *bios;
 * The C runtime uses recomp_context_t and stores these as void* in separate fields.
 * We'll add separate fields in the C runtime's context struct.
 */

/* ============================================================
 * Memory System Interface
 * ============================================================ */
typedef struct ps1_memory ps1_memory_t;

/* Initialize memory system (loads the SLUS_008.44 code section from the disc) */
ps1_memory_t *ps1_memory_init(void);

/* Shutdown memory system */
void ps1_memory_shutdown(ps1_memory_t *mem);

/* Get global memory pointer (for C++ wrapper) */
ps1_memory_t *ps1_get_global_memory(void);

/* Memory read/write functions */
uint8_t  ps1_mem_read8(ps1_memory_t *mem, uint32_t addr);
uint16_t ps1_mem_read16(ps1_memory_t *mem, uint32_t addr);
uint32_t ps1_mem_read32(ps1_memory_t *mem, uint32_t addr);

void ps1_mem_write8(ps1_memory_t *mem, uint32_t addr, uint8_t val);
void ps1_mem_write16(ps1_memory_t *mem, uint32_t addr, uint16_t val);
void ps1_mem_write32(ps1_memory_t *mem, uint32_t addr, uint32_t val);

/* Get global memory pointer (for C++ wrapper) */
ps1_memory_t *ps1_get_global_memory(void);

/* Get BIOS instance pointer (for C++ wrapper) - implemented in ps1_runtime_macros.cpp */
struct ps1_bios_instance; // forward declare
void *ps1_get_bios_instance(void);
void *ps1_get_memory_instance(void);

/* ============================================================
 * GPU Register Handlers (GP0/GPUSTAT)
 * ============================================================ */
/* GP0 write handler - routes to gpu_submit_primitive */
void ps1_gpu_gp0_write(uint32_t value);

/* GPUSTAT read handler - returns ready flags */
uint32_t ps1_gpu_gpustat_read(void);

/* ============================================================
 * GTE (Geometry Transform Engine) Interface
 * ============================================================ */
uint32_t ps1_gte_read_data(ps1_cpu_context_t *ctx, uint8_t reg);
void     ps1_gte_write_data(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val);
uint32_t ps1_gte_read_control(ps1_cpu_context_t *ctx, uint8_t reg);
void     ps1_gte_write_control(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val);
void     ps1_gte_command(ps1_cpu_context_t *ctx, uint32_t op);  /* op: the COP2 instruction */

/* GTE C++ class methods (for ps1::GTE namespace) */
uint32_t ps1_GTE_readData(ps1_cpu_context_t *ctx, uint8_t reg);
void     ps1_GTE_writeData(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val);
uint32_t ps1_GTE_readControl(ps1_cpu_context_t *ctx, uint8_t reg);
void     ps1_GTE_writeControl(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val);

/* ============================================================
 * BIOS / PsyQ dispatch
 * ============================================================ */
/* C-compatible psyq_dispatch for C++ wrapper */
void psyq_dispatch_c(const char *name, recomp_context_t *ctx);

/* ============================================================
 * Recompiled Code Entry Points
 * ============================================================ */
/* Main entry point from SLUS_008.44 (pc0 = 0x80055118) */
void func_80055118(uint8_t *rdram, recomp_context_t *ctx);

/* Dispatcher for indirect calls/jumps */
void recomp_dispatch(uint8_t *rdram, recomp_context_t *ctx, uint32_t addr);

/* ============================================================
 * Initialization
 * ============================================================ */
bool ps1_runtime_init(void);
void ps1_runtime_shutdown(void);

/* Run the recompiled game; returns only if the guest entry point returns */
void ps1_runtime_run(void);

/* VBlank tick helper - called from Bios::drainPendingCallbacks() to advance frames */
void ps1_vblank_tick_if_due(void);

/* Signal yield from recompiled code (called by BREAK macro) */
void ps1_runtime_signal_yield(void);

#ifdef __cplusplus
}
#endif

#endif // PS1_RUNTIME_H