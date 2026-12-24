#include "rsp.h"

#include <stdint.h>
#include <cstdio>
#include <string.h>

#include "state.hpp"
#include "rsp_op.hpp"

namespace {

static RSP::CPUState rsp_state;
static bool rsp_active;
static uint32_t rsp_hi;
static uint32_t rsp_lo;

static void bind_registers(N64Machine *machine)
{
    rsp_state.dmem = machine->sp_mem;
    rsp_state.imem = machine->sp_mem + DMEM_WORDS;
    rsp_state.rdram = reinterpret_cast<uint32_t *>(machine->rdram);
    for (unsigned i = 0; i < 8; i++)
        rsp_state.cp0.cr[i] = &machine->sp_regs[i];
    for (unsigned i = 0; i < 8; i++)
        rsp_state.cp0.cr[i + 8] = &machine->dpc_regs[i];
    rsp_state.cp0.irq = &machine->mi_intr;
}

static bool rsp_dma(N64Machine *machine, bool dram_to_sp, uint32_t length_register)
{
    uint32_t mem = machine->sp_regs[0] & 0x1ff8u;
    uint32_t dram = machine->sp_regs[1] & 0x00fffff8u;
    uint32_t length = ((length_register & 0x0fffu) + 1u + 7u) & ~7u;
    uint32_t count = ((length_register >> 12) & 0xffu) + 1u;
    uint32_t skip = (length_register >> 20) & 0x0fffu;
    /* Match the RSP DMA hardware rule: a row is clipped at the 4 KiB bank edge. */
    if (length > 0x1000u - (mem & 0x0fffu))
        length = 0x1000u - (mem & 0x0fffu);

    machine->sp_regs[4] |= 0x04u;
    for (uint32_t row = 0; row < count; row++) {
        uint32_t local = mem & 0x0fffu;
        uint32_t *sp = machine->sp_mem + ((mem & 0x1000u) ? DMEM_WORDS : 0u);
        for (uint32_t i = 0; i < length; i++) {
            uint32_t dram_address = (dram + i) & (uint32_t)(machine->rdram_size - 1u);
            uint32_t sp_address = (local + i) & 0x0fffu;
            if (dram_to_sp) {
                uint8_t byte = machine->rdram[dram_address];
                WRITE_MEM_U8(sp, sp_address, byte);
            } else {
                uint8_t byte = READ_MEM_U8(sp, sp_address);
                machine->rdram[dram_address] = byte;
            }
        }
        mem = (mem & 0x1000u) | ((mem + length) & 0x0ff8u);
        dram = (dram + length + skip) & 0x00fffff8u;
    }

    machine->sp_regs[0] = mem;
    machine->sp_regs[1] = dram;
    if (dram_to_sp)
        machine->sp_regs[2] = 0x0ff8u;
    else
        machine->sp_regs[3] = 0x0ff8u;
    machine->sp_regs[4] &= ~0x04u;
    return true;
}

static inline int32_t sign_extend_7(uint32_t value)
{
    return (int32_t)(value & 0x40u ? value | 0xffffff80u : value & 0x7fu);
}

using VectorOp = void (*)(RSP::CPUState *, unsigned, unsigned, unsigned, unsigned);
static const VectorOp vector_ops[64] = {
    RSP_VMULF, RSP_VMULU, nullptr, nullptr, RSP_VMUDL, RSP_VMUDM, RSP_VMUDN, RSP_VMUDH,
    RSP_VMACF, RSP_VMACU, nullptr, nullptr, RSP_VMADL, RSP_VMADM, RSP_VMADN, RSP_VMADH,
    RSP_VADD, RSP_VSUB, nullptr, RSP_VABS, RSP_VADDC, RSP_VSUBC, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, RSP_VSAR, nullptr, nullptr,
    RSP_VLT, RSP_VEQ, RSP_VNE, RSP_VGE, RSP_VCL, RSP_VCH, RSP_VCR, RSP_VMRG,
    RSP_VAND, RSP_VNAND, RSP_VOR, RSP_VNOR, RSP_VXOR, RSP_VNXOR, nullptr, nullptr,
    RSP_VRCP, RSP_VRCPL, RSP_VRCPH, RSP_VMOV, RSP_VRSQ, RSP_VRSQL, RSP_VRSQH, RSP_VNOP,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
};

static bool execute_vector_memory(uint32_t instruction, bool store)
{
    unsigned vt = (instruction >> 16) & 31u;
    unsigned base = (instruction >> 21) & 31u;
    unsigned subop = (instruction >> 11) & 31u;
    unsigned element = (instruction >> 7) & 15u;
    int offset = sign_extend_7(instruction);
    using LoadStoreOp = void (*)(RSP::CPUState *, unsigned, unsigned, int, unsigned);
    static const LoadStoreOp loads[16] = {
        RSP_LBV, RSP_LSV, RSP_LLV, RSP_LDV, RSP_LQV, RSP_LRV, RSP_LPV, RSP_LUV,
        RSP_LHV, RSP_LFV, RSP_LWV, RSP_LTV, nullptr, nullptr, nullptr, nullptr
    };
    static const LoadStoreOp stores[16] = {
        RSP_SBV, RSP_SSV, RSP_SLV, RSP_SDV, RSP_SQV, RSP_SRV, RSP_SPV, RSP_SUV,
        RSP_SHV, RSP_SFV, RSP_SWV, RSP_STV, nullptr, nullptr, nullptr, nullptr
    };
    if (subop >= 12u)
        return false;
    LoadStoreOp op = store ? stores[subop] : loads[subop];
    if (!op)
        return false;
    op(&rsp_state, vt, element, offset, base);
    return true;
}

static bool execute_one(N64Machine *machine)
{
    uint32_t pc = rsp_state.pc & 0x0ffcu;
    uint32_t instruction = rsp_state.imem[pc >> 2];
    bool had_delay = rsp_state.has_delay_slot != 0;
    uint32_t delayed_target = rsp_state.branch_target & 0x0ffcu;
    rsp_state.has_delay_slot = 0;
    rsp_state.pc = (pc + 4u) & 0x0ffcu;

    unsigned op = instruction >> 26;
    unsigned rs = (instruction >> 21) & 31u;
    unsigned rt = (instruction >> 16) & 31u;
    unsigned rd = (instruction >> 11) & 31u;
    unsigned sa = (instruction >> 6) & 31u;
    unsigned fn = instruction & 63u;
    int32_t simm = (int16_t)instruction;
    uint32_t uimm = instruction & 0xffffu;
    uint32_t a = rsp_state.sr[rs];
    uint32_t b = rsp_state.sr[rt];
    uint32_t result = 0;
    bool write_rt = false;
    bool write_rd = false;
    bool branch = false;
    uint32_t branch_target = 0;

    if ((instruction >> 25) == 0x25u) {
        unsigned e = (instruction >> 21) & 15u;
        unsigned vt = (instruction >> 16) & 31u;
        unsigned vs = (instruction >> 11) & 31u;
        unsigned vd = (instruction >> 6) & 31u;
        VectorOp vector = vector_ops[fn];
        if (vector)
            vector(&rsp_state, vd, vs, vt, e);
    } else {
        switch (op) {
        case 0x00:
            switch (fn) {
            case 0x00: result = b << sa; write_rd = true; break;
            case 0x02: result = b >> sa; write_rd = true; break;
            case 0x03: result = (uint32_t)((int32_t)b >> sa); write_rd = true; break;
            case 0x04: result = b << (a & 31u); write_rd = true; break;
            case 0x06: result = b >> (a & 31u); write_rd = true; break;
            case 0x07: result = (uint32_t)((int32_t)b >> (a & 31u)); write_rd = true; break;
            case 0x08: branch = true; branch_target = a & 0x0ffcu; break;
            case 0x09: result = (pc + 8u) & 0x0ffcu; write_rd = true; branch = true; branch_target = a & 0x0ffcu; break;
            case 0x0d:
                machine->sp_regs[4] |= 0x03u;
                if (machine->sp_regs[4] & 0x40u)
                    machine->mi_intr |= N64_MI_INTR_SP;
                break;
            case 0x20: case 0x21: result = a + b; write_rd = true; break;
            case 0x22: case 0x23: result = a - b; write_rd = true; break;
            case 0x24: result = a & b; write_rd = true; break;
            case 0x25: result = a | b; write_rd = true; break;
            case 0x26: result = a ^ b; write_rd = true; break;
            case 0x27: result = ~(a | b); write_rd = true; break;
            case 0x2a: result = (int32_t)a < (int32_t)b; write_rd = true; break;
            case 0x2b: result = a < b; write_rd = true; break;
            case 0x0a: if (b == 0) { result = a; write_rd = true; } break;
            case 0x0b: if (b != 0) { result = a; write_rd = true; } break;
            case 0x10: result = rsp_hi; write_rd = true; std::fprintf(stderr, "MFHI rd=%u hi=%08x\\n", rd, rsp_hi); break; /* MFHI */
            case 0x11: rsp_hi = a; break;                       /* MTHI */
            case 0x12: result = rsp_lo; write_rd = true; break; /* MFLO */
            case 0x13: rsp_lo = a; break;                       /* MTLO */
            case 0x18: { /* MULT */
                int64_t product = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
                rsp_lo = (uint32_t)product;
                rsp_hi = (uint32_t)((uint64_t)product >> 32); std::fprintf(stderr, "MULT a=%08x b=%08x product=%016llx hi=%08x lo=%08x\\n", a, b, (unsigned long long)product, rsp_hi, rsp_lo);
                break;
            }
            case 0x19: { /* MULTU */
                uint64_t product = (uint64_t)a * (uint64_t)b;
                rsp_lo = (uint32_t)product;
                rsp_hi = (uint32_t)(product >> 32);
                break;
            }
            case 0x1a: { /* DIV */
                int32_t dividend = (int32_t)a;
                int32_t divisor = (int32_t)b;
                if (!divisor) {
                    rsp_hi = a;
                    rsp_lo = dividend < 0 ? 1u : 0xffffffffu;
                } else if (dividend == INT32_MIN && divisor == -1) {
                    rsp_hi = 0;
                    rsp_lo = (uint32_t)INT32_MIN;
                } else {
                    rsp_hi = (uint32_t)(dividend % divisor);
                    rsp_lo = (uint32_t)(dividend / divisor);
                }
                break;
            }
            case 0x1b: /* DIVU */
                if (!b) { rsp_hi = a; rsp_lo = 0xffffffffu; }
                else { rsp_hi = a % b; rsp_lo = a / b; }
                break;
            default: break;
            }
            break;
        case 0x01:
            switch (rt) {
            case 0x00: branch = (int32_t)a < 0; break;
            case 0x01: branch = (int32_t)a >= 0; break;
            case 0x10: branch = (int32_t)a < 0; result = (pc + 8u) & 0x0ffcu; write_rd = true; rd = 31; break;
            case 0x11: branch = (int32_t)a >= 0; result = (pc + 8u) & 0x0ffcu; write_rd = true; rd = 31; break;
            default: break;
            }
            if (branch) branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu;
            break;
        case 0x02: branch = true; branch_target = (instruction & 0x03ffffffu) << 2 & 0x0ffcu; break;
        case 0x03: result = (pc + 8u) & 0x0ffcu; write_rt = true; rt = 31; branch = true; branch_target = (instruction & 0x03ffffffu) << 2 & 0x0ffcu; break;
        case 0x04: branch = a == b; branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu; break;
        case 0x05: branch = a != b; branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu; break;
        case 0x06: branch = (int32_t)a <= 0; branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu; break;
        case 0x07: branch = (int32_t)a > 0; branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu; break;
        case 0x08: case 0x09: result = a + (uint32_t)simm; write_rt = true; break;
        case 0x0a: result = (int32_t)a < simm; write_rt = true; break;
        case 0x0b: result = a < (uint32_t)simm; write_rt = true; break;
        case 0x0c: result = a & uimm; write_rt = true; break;
        case 0x0d: result = a | uimm; write_rt = true; break;
        case 0x0e: result = a ^ uimm; write_rt = true; break;
        case 0x0f: result = uimm << 16; write_rt = true; break;
        case 0x10:
            if (rs == 0u) {
                (void)RSP_MFC0(&rsp_state, rt, rd);
            } else if (rs == 4u) {
                (void)RSP_MTC0(&rsp_state, rd, rt);
                if (rd == RSP::CP0_REGISTER_DMA_READ_LENGTH)
                    (void)rsp_dma(machine, true, machine->sp_regs[2]);
                else if (rd == RSP::CP0_REGISTER_DMA_WRITE_LENGTH)
                    (void)rsp_dma(machine, false, machine->sp_regs[3]);
                else if (rd == RSP::CP0_REGISTER_CMD_START) {
                    machine->dpc_start_valid = false;
                    machine->dpc_end_valid = false;
                } else if (rd == RSP::CP0_REGISTER_CMD_END) {
                    machine->dpc_end_valid = true;
                    n64_machine_rdp_flush(machine);
                } else if (rd == RSP::CP0_REGISTER_CMD_STATUS &&
                           !(machine->dpc_regs[3] & 0x02u)) {
                    n64_machine_rdp_flush(machine);
                }
            }
            break;
        case 0x12:
            if (rs == 0u) RSP_MFC2(&rsp_state, rt, rd, (instruction >> 7) & 15u);
            else if (rs == 2u) RSP_CFC2(&rsp_state, rt, rd);
            else if (rs == 4u) RSP_MTC2(&rsp_state, rt, rd, (instruction >> 7) & 15u);
            else if (rs == 6u) RSP_CTC2(&rsp_state, rt, rd);
            break;
        case 0x20: result = (uint32_t)(int32_t)(int8_t)READ_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu); write_rt = true; break;
        case 0x21: result = (uint32_t)(int32_t)(int16_t)READ_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu); write_rt = true; break;
        case 0x23: result = READ_MEM_U32(rsp_state.dmem, (a + (uint32_t)simm) & 0xffcu); write_rt = true; break;
        case 0x24: result = READ_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu); write_rt = true; break;
        case 0x25: result = READ_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu); write_rt = true; break;
        case 0x28: WRITE_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu, (uint8_t)b); break;
        case 0x29: WRITE_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu, (uint16_t)b); break;
        case 0x2b: { unsigned addr = (a + (uint32_t)simm) & 0xffcu; std::fprintf(stderr, "SW rt=%u a=%08x b=%08x addr=%08x dmem=%p\\n", rt, a, b, addr, (void *)rsp_state.dmem); WRITE_MEM_U32(rsp_state.dmem, addr, b); std::fprintf(stderr, "SW after dmem[%u]=%08x\\n", addr >> 2, rsp_state.dmem[addr >> 2]); break; }
        case 0x32: (void)execute_vector_memory(instruction, false); break;
        case 0x3a: (void)execute_vector_memory(instruction, true); break;
        default: break;
        }
    }

    if (write_rt && rt) rsp_state.sr[rt] = result;
    if (write_rd && rd) { rsp_state.sr[rd] = result; std::fprintf(stderr, "COMMIT rd=%u result=%08x\\n", rd, result); }
    rsp_state.sr[0] = 0;

    if (had_delay) {
        rsp_state.pc = delayed_target;
        rsp_state.has_delay_slot = 0;
    } else if (branch) {
        rsp_state.has_delay_slot = 1;
        rsp_state.branch_target = branch_target;
    }

    if (machine->sp_regs[4] & SP_STATUS_SSTEP)
        machine->sp_regs[4] |= SP_STATUS_HALT;

    return (machine->sp_regs[4] & SP_STATUS_HALT) == 0;
}

} // namespace

extern "C" void n64_rsp_reset(void)
{
    memset(&rsp_state, 0, sizeof(rsp_state));
    rsp_hi = 0;
    rsp_lo = 0;
    rsp_active = false;
}

extern "C" void n64_rsp_run_pending(N64Machine *machine, uint32_t instruction_budget)
{
    if (!machine || !machine->rdram || !machine->rdram_size)
        return;

    if (machine->sp_task_pending && !rsp_active) {
        machine->sp_task_pending = false;
        rsp_active = true;
        rsp_state.pc = machine->sp_pc & 0x0ffcu;
        rsp_state.has_delay_slot = 0;
    }
    if (!rsp_active)
        return;

    bind_registers(machine);
    if (machine->sp_regs[4] & SP_STATUS_HALT)
        rsp_active = false;
    uint32_t executed = 0;
    while (rsp_active && executed < instruction_budget) {
        if (!execute_one(machine)) {
            rsp_active = false;
            break;
        }
        executed++;
    }

    if (machine->sp_regs[4] & SP_STATUS_BROKE) {
        if (machine->sp_regs[4] & SP_STATUS_INTR_BREAK)
            machine->mi_intr |= N64_MI_INTR_SP;
        rsp_active = false;
    }

    machine->sp_pc = rsp_state.pc & 0x0ffcu;
}
