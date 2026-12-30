#include "rsp.h"

#include <stdint.h>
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
    /* The RSP COP0 bank is the eight SP registers. DPC registers are
     * a separate MMIO block and are not addressable through COP0. */
    for (unsigned i = 0; i < 8; i++)
        rsp_state.cp0.cr[i] = &machine->sp_regs[i];
    rsp_state.cp0.irq = &machine->mi_intr;
}

static inline int32_t sign_extend_7(uint32_t value)
{
    return (int32_t)(value & 0x40u ? value | 0xffffff80u : value & 0x7fu);
}

using VectorOp = void (*)(RSP::CPUState *, unsigned, unsigned, unsigned, unsigned);
static const VectorOp vector_ops[64] = {
    RSP_VMULF, RSP_VMULU, RSP_VRNDP, RSP_VMULQ, RSP_VMUDL, RSP_VMUDM, RSP_VMUDN, RSP_VMUDH,
    RSP_VMACF, RSP_VMACU, RSP_VRNDN, RSP_VMACQ, RSP_VMADL, RSP_VMADM, RSP_VMADN, RSP_VMADH,
    RSP_VADD, RSP_VSUB, RSP_RESERVED, RSP_VABS, RSP_VADDC, RSP_VSUBC, RSP_RESERVED, RSP_RESERVED,
    RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_VSAR, RSP_RESERVED, RSP_RESERVED,
    RSP_VLT, RSP_VEQ, RSP_VNE, RSP_VGE, RSP_VCL, RSP_VCH, RSP_VCR, RSP_VMRG,
    RSP_VAND, RSP_VNAND, RSP_VOR, RSP_VNOR, RSP_VXOR, RSP_VNXOR, RSP_RESERVED, RSP_RESERVED,
    RSP_VRCP, RSP_VRCPL, RSP_VRCPH, RSP_VMOV, RSP_VRSQ, RSP_VRSQL, RSP_VRSQH, RSP_VNOP,
    RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED, RSP_RESERVED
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

static bool execute_one(N64Machine *machine, bool *stalled)
{
    if (stalled) *stalled = false;
    uint32_t pc = rsp_state.pc & 0x0ffcu;
    uint32_t instruction = rsp_state.imem[pc >> 2];

    /* RSP MTC0 to RD_LEN/WR_LEN stalls in place while DMA_FULL is set.
     * The scheduler still advances the RCP after this instruction slot, so
     * the active DMA can release a queue entry before the next retry. */
    if ((instruction >> 26) == 0x10u &&
        ((instruction >> 21) & 31u) == 4u &&
        ((((instruction >> 11) & 31u) == 2u) ||
         (((instruction >> 11) & 31u) == 3u)) &&
        (machine->sp_regs[4] & 0x08u)) {
        /*
         * This is a pipeline stall, not a retired instruction. Return to the
         * machine scheduler immediately so the queued DMA can advance before
         * the RSP retries RD_LEN/WR_LEN. Repeatedly "executing" the same MTC0
         * inside one instruction budget starves the shared RCP timeline.
         */
        if (stalled) *stalled = true;
        return true;
    }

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
    bool branch_instruction = false;
    uint32_t branch_target = 0;

    if ((instruction >> 25) == 0x25u) {
        unsigned e = (instruction >> 21) & 15u;
        unsigned vt = (instruction >> 16) & 31u;
        unsigned vs = (instruction >> 11) & 31u;
        unsigned vd = (instruction >> 6) & 31u;
        VectorOp vector = vector_ops[fn];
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
            case 0x08: branch = true; branch_instruction = true; branch_target = a & 0x0ffcu; break;
            case 0x09: result = (pc + 8u) & 0x0ffcu; write_rd = true; branch = true; branch_instruction = true; branch_target = a & 0x0ffcu; break;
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
            case 0x10: result = rsp_hi; write_rd = true; break; /* MFHI */
            case 0x11: rsp_hi = a; break;                       /* MTHI */
            case 0x12: result = rsp_lo; write_rd = true; break; /* MFLO */
            case 0x13: rsp_lo = a; break;                       /* MTLO */
            case 0x18: { /* MULT */
                int64_t product = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
                rsp_lo = (uint32_t)product;
                rsp_hi = (uint32_t)((uint64_t)product >> 32);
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
        case 0x01: {
            bool likely = false;
            bool link = false;
            bool condition = false;
            switch (rt) {
            case 0x00: condition = (int32_t)a < 0; break;       /* BLTZ */
            case 0x01: condition = (int32_t)a >= 0; break;      /* BGEZ */
            case 0x02: condition = (int32_t)a < 0; likely = true; break;  /* BLTZL */
            case 0x03: condition = (int32_t)a >= 0; likely = true; break; /* BGEZL */
            case 0x10: condition = (int32_t)a < 0; link = true; break;   /* BLTZAL */
            case 0x11: condition = (int32_t)a >= 0; link = true; break;  /* BGEZAL */
            case 0x12: condition = (int32_t)a < 0; likely = true; link = true; break;  /* BLTZALL */
            case 0x13: condition = (int32_t)a >= 0; likely = true; link = true; break; /* BGEZALL */
            default: break;
            }
            if (likely && !condition) {
                /* A not-taken branch-likely annuls its delay-slot instruction. */
                rsp_state.pc = (pc + 8u) & 0x0ffcu;
            } else {
                branch = condition;
                branch_instruction = true;
                branch_target = condition ?
                    (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu :
                    (pc + 8u) & 0x0ffcu;
                if (link && condition) {
                    result = (pc + 8u) & 0x0ffcu;
                    write_rd = true;
                    rd = 31u;
                }
            }
            break;
        }
        case 0x02: branch = true; branch_instruction = true; branch_target = (instruction & 0x03ffffffu) << 2 & 0x0ffcu; break;
        case 0x03: result = (pc + 8u) & 0x0ffcu; write_rt = true; rt = 31; branch = true; branch_instruction = true; branch_target = (instruction & 0x03ffffffu) << 2 & 0x0ffcu; break;
        case 0x04: branch = a == b; branch_instruction = true; branch_target = branch ? (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu : (pc + 8u) & 0x0ffcu; break;
        case 0x05: branch = a != b; branch_instruction = true; branch_target = branch ? (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu : (pc + 8u) & 0x0ffcu; break;
        case 0x06: branch = (int32_t)a <= 0; branch_instruction = true; branch_target = branch ? (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu : (pc + 8u) & 0x0ffcu; break;
        case 0x07: branch = (int32_t)a > 0; branch_instruction = true; branch_target = branch ? (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu : (pc + 8u) & 0x0ffcu; break;
        case 0x14: case 0x15: case 0x16: case 0x17: {
            bool taken = op == 0x14u ? a == b :
                         op == 0x15u ? a != b :
                         op == 0x16u ? (int32_t)a <= 0 :
                                       (int32_t)a > 0;
            if (taken) {
                branch = true;
                branch_instruction = true;
                branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu;
            } else {
                /* Branch-likely annuls the instruction in the delay slot. */
                rsp_state.pc = (pc + 8u) & 0x0ffcu;
            }
            break;
        }
        case 0x08: case 0x09: result = a + (uint32_t)simm; write_rt = true; break;
        case 0x0a: result = (int32_t)a < simm; write_rt = true; break;
        case 0x0b: result = a < (uint32_t)simm; write_rt = true; break;
        case 0x0c: result = a & uimm; write_rt = true; break;
        case 0x0d: result = a | uimm; write_rt = true; break;
        case 0x0e: result = a ^ uimm; write_rt = true; break;
        case 0x0f: result = uimm << 16; write_rt = true; break;
        case 0x10: {
            /* RSP COP0 exposes both the SP register bank (0..7) and
             * the DPC register bank (8..15). Libdragon's RSP display-list
             * paths use the latter to submit RDP work without involving
             * the CPU's MMIO path. */
            if (rd >= 16u)
                break;
            uint32_t address = rd < 8u ?
                N64_SP_REG_BASE + rd * 4u :
                N64_DPC_BASE + (rd - 8u) * 4u;
            if (rs == 0u) {
                uint32_t value = 0;
                if (n64_bus_read32(machine, address, &value) && rt)
                    rsp_state.sr[rt] = value;
            } else if (rs == 4u) {
                (void)n64_bus_write32(machine, address, rsp_state.sr[rt]);
            }
            break;
        }
        case 0x12:
            if (rs == 0u) RSP_MFC2(&rsp_state, rt, rd, (instruction >> 7) & 15u);
            else if (rs == 2u) RSP_CFC2(&rsp_state, rt, rd);
            else if (rs == 4u) RSP_MTC2(&rsp_state, rt, rd, (instruction >> 7) & 15u);
            else if (rs == 6u) RSP_CTC2(&rsp_state, rt, rd);
            else if (rs == 8u) {
                /* BC2F/BC2T and their likely forms test the RSP's
                 * vector-condition flag. Unlike a scalar COP1 condition,
                 * VCC is a lane mask; the architectural branch condition
                 * is the low condition bit exposed by CFC2. */
                bool condition = rsp_state.cp2.flags[RSP::RSP_VCC].e[8] != 0;
                bool likely = (rt & 2u) != 0;
                bool truth = (rt & 1u) != 0;
                if (condition == truth) {
                    branch = true;
                    branch_instruction = true;
                    branch_target = (pc + 4u + (uint32_t)(simm * 4)) & 0x0ffcu;
                } else if (likely) {
                    /* BC2FL/BC2TL annul the delay slot when not taken. */
                    rsp_state.pc = (pc + 8u) & 0x0ffcu;
                } else {
                    branch_instruction = true;
                    branch_target = (pc + 8u) & 0x0ffcu;
                }
            }
            break;
        case 0x20: result = (uint32_t)(int32_t)(int8_t)READ_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu); write_rt = true; break;
        case 0x21: result = (uint32_t)(int32_t)(int16_t)READ_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu); write_rt = true; break;
        case 0x22: { /* LWL, big-endian word merge. */
            uint32_t addr = (a + (uint32_t)simm) & 0x0fffu;
            uint32_t word = READ_MEM_U32(rsp_state.dmem, addr & 0x0ffcu);
            unsigned shift = (addr & 3u) * 8u;
            uint32_t preserve = shift ? ((1u << shift) - 1u) : 0u;
            result = (word << shift) | (b & preserve);
            write_rt = true;
            break;
        }
        case 0x23: { uint32_t addr = (a + (uint32_t)simm) & 0xffcu; result = READ_MEM_U32(rsp_state.dmem, addr); write_rt = true; break; }
        case 0x26: { /* LWR, big-endian word merge. */
            uint32_t addr = (a + (uint32_t)simm) & 0x0fffu;
            uint32_t word = READ_MEM_U32(rsp_state.dmem, addr & 0x0ffcu);
            unsigned offset = addr & 3u;
            unsigned shift = (3u - offset) * 8u;
            uint32_t preserve = offset == 3u ? 0u : (0xffffffffu << ((offset + 1u) * 8u));
            result = (word >> shift) | (b & preserve);
            write_rt = true;
            break;
        }
        case 0x24: result = READ_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu); write_rt = true; break;
        case 0x25: result = READ_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu); write_rt = true; break;
        case 0x28: WRITE_MEM_U8(rsp_state.dmem, (a + (uint32_t)simm) & 0xfffu, (uint8_t)b); break;
        case 0x29: WRITE_MEM_U16(rsp_state.dmem, (a + (uint32_t)simm) & 0xffeu, (uint16_t)b); break;
        case 0x2a: { /* SWL, big-endian word merge. */
            uint32_t addr = (a + (uint32_t)simm) & 0x0fffu;
            uint32_t aligned = addr & 0x0ffcu;
            unsigned shift = (addr & 3u) * 8u;
            uint32_t mask = 0xffffffffu >> shift;
            uint32_t old = READ_MEM_U32(rsp_state.dmem, aligned);
            WRITE_MEM_U32(rsp_state.dmem, aligned, (old & ~mask) | ((b >> shift) & mask));
            break;
        }
        case 0x2b: { uint32_t addr = (a + (uint32_t)simm) & 0xffcu; WRITE_MEM_U32(rsp_state.dmem, addr, b); break; }
        case 0x2e: { /* SWR, big-endian word merge. */
            uint32_t addr = (a + (uint32_t)simm) & 0x0fffu;
            uint32_t aligned = addr & 0x0ffcu;
            unsigned shift = (3u - (addr & 3u)) * 8u;
            uint32_t mask = 0xffffffffu << shift;
            uint32_t old = READ_MEM_U32(rsp_state.dmem, aligned);
            WRITE_MEM_U32(rsp_state.dmem, aligned, (old & ~mask) | ((b << shift) & mask));
            break;
        }
        case 0x32: (void)execute_vector_memory(instruction, false); break;
        case 0x3a: (void)execute_vector_memory(instruction, true); break;
        default: break;
        }
    }

    if (write_rt && rt) rsp_state.sr[rt] = result;
    if (write_rd && rd) rsp_state.sr[rd] = result;
    rsp_state.sr[0] = 0;

    if (had_delay) {
        rsp_state.pc = delayed_target;
        rsp_state.has_delay_slot = 0;
    } else if (branch_instruction) {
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

    /* A HALT written through SP_STATUS can stop an active task between
     * scheduler slices. Retire that execution context before accepting a
     * subsequent CLR_HALT request, otherwise the pending restart can be
     * swallowed while rsp_active still reflects the old task. */
    if (rsp_active && (machine->sp_regs[4] & SP_STATUS_HALT))
        rsp_active = false;

    if (machine->sp_task_pending && !rsp_active) {
        machine->sp_task_pending = false;
        rsp_active = true;
        rsp_state.pc = machine->sp_pc & 0x0ffcu;
        rsp_state.has_delay_slot = 0;
        rsp_state.branch_target = 0;
    }
    if (!rsp_active)
        return;

    bind_registers(machine);
    uint32_t executed = 0;
    while (rsp_active && executed < instruction_budget) {
        bool stalled = false;
        if (!execute_one(machine, &stalled)) {
            rsp_active = false;
            break;
        }
        if (stalled)
            break;
        executed++;
    }

    if (machine->sp_regs[4] & SP_STATUS_BROKE) {
        if (machine->sp_regs[4] & SP_STATUS_INTR_BREAK)
            machine->mi_intr |= N64_MI_INTR_SP;
        rsp_active = false;
    }

    machine->sp_pc = rsp_state.pc & 0x0ffcu;
}
