#pragma once

#include <stdint.h>

/* Runs guest code from RAM with an R3000A interpreter, starting at entry_pc,
   until the function returns to its caller.
   rdram    = 2 MB guest RAM.
   ctx      = recomp_context_t shared with the recompiled code.
   entry_pc = guest address of the first instruction.
   Used for overlays and for library code that the recompiler replaced with
   HLE stubs. Calls into the main executable go back to recomp_dispatch. */
void ps1_interp_call(uint8_t* rdram, void* ctx, uint32_t entry_pc);
