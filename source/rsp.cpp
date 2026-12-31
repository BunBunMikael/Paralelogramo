#include "rsp.h"

#include <string.h>

#include "rsp_jit.hpp"
#include "machine.h"

namespace {

static RSP::JIT::CPU rsp_cpu;
static bool rsp_active;
static bool rsp_waiting_dma;

static void bind_machine(N64Machine *machine)
{
    RSP::CPUState &state = rsp_cpu.get_state();
    rsp_cpu.set_dmem(machine->sp_mem);
    rsp_cpu.set_imem(machine->sp_mem + (DMEM_SIZE / sizeof(uint32_t)));
    rsp_cpu.set_rdram(reinterpret_cast<uint32_t *>(machine->rdram));

    for (unsigned i = 0; i < 8; i++)
        state.cp0.cr[i] = &machine->sp_regs[i];
    for (unsigned i = 0; i < 8; i++)
        state.cp0.cr[i + 8] = &machine->dpc_regs[i];
    state.cp0.irq = &machine->mi_intr;
}

static uint32_t cop0_address(unsigned rd)
{
    return rd < 8u ? N64_SP_REG_BASE + rd * 4u :
                     N64_DPC_BASE + (rd - 8u) * 4u;
}

} // namespace

/*
 * These two callbacks are the upstream ParaLLEl-RSP CPU's platform boundary.
 * Register accesses are routed through the console's existing MMIO bus so
 * DMA, semaphore, status, and DPC side effects remain owned by the machine.
 */
extern "C" int RSP_MFC0(RSP::CPUState *state, unsigned rt, unsigned rd)
{
    rd &= 15u;
    uint32_t value = 0;
    N64Machine *machine = nullptr;

    /* The active machine is recovered from the MMIO register pointers. */
    if (rd < 8u)
        machine = reinterpret_cast<N64Machine *>(
            reinterpret_cast<uint8_t *>(state->cp0.cr[rd]) -
            offsetof(N64Machine, sp_regs) - rd * sizeof(uint32_t));
    else
        machine = reinterpret_cast<N64Machine *>(
            reinterpret_cast<uint8_t *>(state->cp0.cr[rd]) -
            offsetof(N64Machine, dpc_regs) - (rd - 8u) * sizeof(uint32_t));

    if (machine && n64_bus_read32(machine, cop0_address(rd), &value) && rt)
        state->sr[rt] = value;
    return RSP::MODE_CONTINUE;
}

extern "C" int RSP_MTC0(RSP::CPUState *state, unsigned rd, unsigned rt)
{
    rd &= 15u;
    N64Machine *machine = nullptr;

    if (rd < 8u)
        machine = reinterpret_cast<N64Machine *>(
            reinterpret_cast<uint8_t *>(state->cp0.cr[rd]) -
            offsetof(N64Machine, sp_regs) - rd * sizeof(uint32_t));
    else
        machine = reinterpret_cast<N64Machine *>(
            reinterpret_cast<uint8_t *>(state->cp0.cr[rd]) -
            offsetof(N64Machine, dpc_regs) - (rd - 8u) * sizeof(uint32_t));

    if (!machine)
        return RSP::MODE_CHECK_FLAGS;

    const uint32_t value = state->sr[rt];
    if (!n64_bus_write32(machine, cop0_address(rd), value))
        return RSP::MODE_CHECK_FLAGS;

    /* ParaLLEl-RSP yields at DMA submission. The machine scheduler owns the
     * transfer and resumes the upstream CPU after the queued DMA completes. */
    if (rd == 2u || rd == 3u)
        return RSP::MODE_DMA_READ;

    if (rd == 4u &&
        ((machine->sp_regs[4] & 1u) || (machine->mi_intr & N64_MI_INTR_SP)))
        return RSP::MODE_CHECK_FLAGS;

    return RSP::MODE_CONTINUE;
}

extern "C" void n64_rsp_reset(void)
{
    RSP::CPUState &state = rsp_cpu.get_state();
    state = RSP::CPUState{};
    rsp_active = false;
    rsp_waiting_dma = false;
}

extern "C" void n64_rsp_run_pending(N64Machine *machine, uint32_t instruction_budget)
{
    (void)instruction_budget;
    if (!machine || !machine->rdram || !machine->rdram_size)
        return;

    RSP::CPUState &state = rsp_cpu.get_state();

    if (rsp_active && (machine->sp_regs[4] & 1u)) {
        rsp_active = false;
        rsp_waiting_dma = false;
    }

    if (machine->sp_task_pending && !rsp_active) {
        machine->sp_task_pending = false;
        rsp_active = true;
        rsp_waiting_dma = false;
        state.pc = machine->sp_pc & 0x0ffcu;
        state.has_delay_slot = 0;
        state.branch_target = 0;
        state.dirty_blocks = ~0u;
    }

    if (!rsp_active)
        return;

    if (rsp_waiting_dma) {
        if (machine->sp_dma_count)
            return;
        rsp_waiting_dma = false;
    }

    bind_machine(machine);
    const RSP::ReturnMode mode = rsp_cpu.run();

    if (mode == RSP::MODE_DMA_READ)
        rsp_waiting_dma = true;
    else if (mode == RSP::MODE_BREAK ||
             (machine->sp_regs[4] & 1u))
        rsp_active = false;

    machine->sp_pc = state.pc & 0x0ffcu;
}
