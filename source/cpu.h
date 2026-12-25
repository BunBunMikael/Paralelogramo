#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "machine.h"

typedef struct { uint32_t page_mask, entry_hi, entry_lo0, entry_lo1; } N64TlbEntry;

typedef struct {
    uint64_t gpr[32];
    uint64_t fpr[32];
    uint32_t fcr31;
    bool fpu_exception_pending;
    uint64_t hi, lo;
    uint64_t pc, next_pc;
    uint64_t cp0[32];
    N64TlbEntry tlb[32];
    uint64_t ll_address;
    uint32_t ll_version;
    bool llbit;
    bool delay_slot;
    uint64_t branch_pc;
    bool halted;
    bool waiting;
    uint64_t instructions;
    uint8_t count_cycle_remainder;
} N64Cpu;

#ifdef __cplusplus
extern "C" {
#endif

void n64_cpu_reset(N64Cpu *cpu);
bool n64_cpu_boot_hle(N64Cpu *cpu, N64Machine *machine);
bool n64_cpu_step(N64Cpu *cpu, N64Machine *machine);
void n64_cpu_run(N64Cpu *cpu, N64Machine *machine, uint32_t instruction_budget);

#ifdef __cplusplus
}
#endif
