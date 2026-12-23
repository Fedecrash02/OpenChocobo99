// C++ implementation for ps1_runtime_macros.h
// Provides global instances and C-compatible accessors

#include "ps1_runtime_macros.h"

namespace ps1 {

// Global BIOS instance
namespace bios {
Bios g_bios_instance;
} // namespace bios

// Global Memory instance
Memory g_memory_instance;

} // namespace ps1

extern "C" {

// C-compatible accessors for global instances
void* ps1_get_bios_instance(void) {
    return &ps1::bios::g_bios_instance;
}

void* ps1_get_memory_instance(void) {
    return &ps1::g_memory_instance;
}

} // extern "C"

// C++ wrapper for psyq_dispatch - called by recompiled code (C++ linkage)
// Bridges C++ recomp_context to C recomp_context_t (same memory layout for base)
void psyq_dispatch(const char* name, struct recomp_context* ctx_cpp) {
    extern void psyq_dispatch_c(const char*, recomp_context_t*);
    psyq_dispatch_c(name, reinterpret_cast<recomp_context_t*>(ctx_cpp));
}

// Forward declaration of recompiled code's recomp_dispatch (C++ linkage)
extern void recomp_dispatch(uint8_t* rdram, struct recomp_context* ctx, uint32_t addr);

// C-compatible wrapper for recomp_dispatch - called by C runtime
extern "C" void recomp_dispatch_c(uint8_t* rdram, recomp_context_t* ctx, uint32_t addr) {
    recomp_dispatch(rdram, reinterpret_cast<struct recomp_context*>(ctx), addr);
}