#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "machine.h"
#include "rsp.h"

static uint32_t i_type(unsigned op, unsigned rs, unsigned rt, int imm)
{
    return (op << 26) | (rs << 21) | (rt << 16) | (uint16_t)imm;
}

static uint32_t r_type(unsigned rs, unsigned rt, unsigned rd, unsigned fn)
{
    return (rs << 21) | (rt << 16) | (rd << 11) | fn;
}

int main()
{
    N64Machine machine = {};
    machine.rdram = (uint8_t *)calloc(1, N64_RDRAM_BASE_SIZE);
    assert(machine.rdram);
    machine.rdram_size = N64_RDRAM_BASE_SIZE;
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;

    /* ADDIU r8,1; BEQ r8,r8,+2; delay-slot ADDIU r9,2;
     * skipped ADDIU r9,99; ADDU r10,r8,r9; SW r10,0(r0); BREAK. */
    const unsigned imem = 0x1000u / sizeof(uint32_t);
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 1);
    machine.sp_mem[imem + 1] = i_type(0x04, 8, 8, 2);
    machine.sp_mem[imem + 2] = i_type(0x09, 0, 9, 2);
    machine.sp_mem[imem + 3] = i_type(0x09, 0, 9, 99);
    machine.sp_mem[imem + 4] = r_type(8, 9, 10, 0x21);
    machine.sp_mem[imem + 5] = i_type(0x2b, 0, 10, 0);
    machine.sp_mem[imem + 6] = 0x0000000du;

    for (unsigned i = 0; i < 8 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);

    uint32_t result = 0;
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000000u, &result));
    assert(result == 3u);

    n64_rsp_reset();

    /* RSP DMA wraps within the selected 4 KiB DMEM bank. */

    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    memset(machine.rdram, 0, machine.rdram_size);
    for (unsigned i = 0; i < 16; i++)
        machine.rdram[0x100u + i] = (uint8_t)(0xa0u + i);
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 0x0ff8);
    machine.sp_mem[imem + 1] = (0x10u << 26) | (4u << 21) | (8u << 16) | (0u << 11); /* MTC0 SP_MEM_ADDR */
    machine.sp_mem[imem + 2] = i_type(0x09, 0, 9, 0x100);
    machine.sp_mem[imem + 3] = (0x10u << 26) | (4u << 21) | (9u << 16) | (1u << 11); /* MTC0 SP_DRAM_ADDR */
    machine.sp_mem[imem + 4] = i_type(0x09, 0, 10, 8);
    machine.sp_mem[imem + 5] = (0x10u << 26) | (4u << 21) | (10u << 16) | (2u << 11); /* MTC0 SP_RD_LEN */
    machine.sp_mem[imem + 6] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 1u) != 0);
    for (unsigned i = 0; i < 16; i++) {
        uint8_t value = 0;
        uint32_t address = 0x04000ff8u + i;
        if (address >= 0x04001000u)
            address -= 0x1000u;
        assert(n64_bus_read8(&machine, address, &value));
        assert(value == (uint8_t)(0xa0u + i));
    }

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* Exercise the scalar HI/LO multiply and divide datapath. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, -7);
    machine.sp_mem[imem + 1] = i_type(0x09, 0, 9, 3);
    machine.sp_mem[imem + 2] = r_type(8, 9, 0, 0x18); /* mult */
    machine.sp_mem[imem + 3] = r_type(0, 0, 10, 0x12); /* mflo */
    machine.sp_mem[imem + 4] = r_type(0, 0, 11, 0x10); /* mfhi */
    machine.sp_mem[imem + 5] = i_type(0x2b, 0, 10, 0);
    machine.sp_mem[imem + 6] = i_type(0x2b, 0, 11, 4);
    machine.sp_mem[imem + 7] = r_type(8, 9, 0, 0x1a); /* div */
    machine.sp_mem[imem + 8] = r_type(0, 0, 12, 0x12); /* mflo */
    machine.sp_mem[imem + 9] = r_type(0, 0, 13, 0x10); /* mfhi */
    machine.sp_mem[imem + 10] = i_type(0x2b, 0, 12, 8);
    machine.sp_mem[imem + 11] = i_type(0x2b, 0, 13, 12);
    machine.sp_mem[imem + 12] = i_type(0x23, 0, 14, 4);  /* LW r14,4(r0). */
    machine.sp_mem[imem + 13] = i_type(0x2b, 0, 14, 16); /* SW r14,16(r0). */
    machine.sp_mem[imem + 14] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    uint32_t value = 0;
    assert(n64_bus_read32(&machine, 0x04000000u, &value) && value == 0xffffffebu);
    assert(n64_bus_read32(&machine, 0x04000004u, &value) && value == 0xffffffffu);
    assert(n64_bus_read32(&machine, 0x04000008u, &value) && value == 0xfffffffeu);
    assert(n64_bus_read32(&machine, 0x0400000cu, &value) && value == 0xffffffffu);
    assert(n64_bus_read32(&machine, 0x04000010u, &value) && value == 0xffffffffu);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    assert(n64_bus_write32(&machine, 0x04000100u, 0x11223344u));
    assert(n64_bus_write32(&machine, 0x04000110u, 0x11223344u));
    assert(n64_bus_write32(&machine, 0x04000114u, 0x55667788u));
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* LWL/LWR and SWL/SWR use big-endian merge semantics. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 0x100);
    machine.sp_mem[imem + 1] = i_type(0x0f, 0, 9, 0xaabb);
    machine.sp_mem[imem + 2] = i_type(0x0d, 9, 9, 0xccdd);
    machine.sp_mem[imem + 3] = r_type(9, 0, 10, 0x21);
    machine.sp_mem[imem + 4] = i_type(0x22, 8, 10, 1);
    machine.sp_mem[imem + 5] = r_type(9, 0, 11, 0x21);
    machine.sp_mem[imem + 6] = i_type(0x26, 8, 11, 2);
    machine.sp_mem[imem + 7] = i_type(0x2b, 0, 10, 0x120);
    machine.sp_mem[imem + 8] = i_type(0x2b, 0, 11, 0x124);
    machine.sp_mem[imem + 9] = i_type(0x09, 0, 8, 0x110);
    machine.sp_mem[imem + 10] = i_type(0x2a, 8, 9, 1);
    machine.sp_mem[imem + 11] = i_type(0x09, 0, 8, 0x114);
    machine.sp_mem[imem + 12] = i_type(0x2e, 8, 9, 2);
    machine.sp_mem[imem + 13] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000120u, &value) && value == 0x223344ddu);
    assert(n64_bus_read32(&machine, 0x04000124u, &value) && value == 0xaa112233u);
    assert(n64_bus_read32(&machine, 0x04000110u, &value) && value == 0x11aabbccu);
    assert(n64_bus_read32(&machine, 0x04000114u, &value) && value == 0xbbccdd88u);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    machine.sp_mem[0] = 0x00010002u;
    machine.sp_mem[1] = 0x00030004u;
    machine.sp_mem[2] = 0x00050006u;
    machine.sp_mem[3] = 0x00070008u;
    machine.sp_mem[4] = 0x000a000bu;
    machine.sp_mem[5] = 0x000c000du;
    machine.sp_mem[6] = 0x000e000fu;
    machine.sp_mem[7] = 0x00100011u;
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* LQV v1,0(r0); LQV v2,16(r0); VADD v3,v1,v2; SQV v3,32(r0); BREAK. */
    machine.sp_mem[imem + 0] = i_type(0x32, 0, 1, 4 << 11);
    machine.sp_mem[imem + 1] = i_type(0x32, 0, 2, (4 << 11) | 1);
    machine.sp_mem[imem + 2] = (0x12u << 26) | (0x10u << 21) | (2u << 16) |
                               (1u << 11) | (3u << 6) | 0x10u;
    machine.sp_mem[imem + 3] = i_type(0x3a, 0, 3, (4 << 11) | 2);
    machine.sp_mem[imem + 4] = 0x0000000du;
    for (unsigned i = 0; i < 8 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    const uint32_t vector_sum[4] = {
        0x000b000du, 0x000f0011u, 0x00130015u, 0x00170019u
    };
    for (unsigned i = 0; i < 4; i++) {
        assert(n64_bus_read32(&machine, 0x04000020u + i * 4u, &value));
        assert(value == vector_sum[i]);
    }

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* MTC2/MFC2, CTC2/CFC2, including odd-byte element transfers. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 0x1234);
    machine.sp_mem[imem + 1] = (0x12u << 26) | (4u << 21) | (8u << 16) | (1u << 11);
    machine.sp_mem[imem + 2] = (0x12u << 26) | (0u << 21) | (9u << 16) | (1u << 11);
    machine.sp_mem[imem + 3] = i_type(0x2b, 0, 9, 0x20);
    machine.sp_mem[imem + 4] = i_type(0x09, 0, 10, 3);
    machine.sp_mem[imem + 5] = (0x12u << 26) | (6u << 21) | (10u << 16);
    machine.sp_mem[imem + 6] = (0x12u << 26) | (2u << 21) | (11u << 16);
    machine.sp_mem[imem + 7] = i_type(0x2b, 0, 11, 0x24);
    machine.sp_mem[imem + 8] = i_type(0x09, 0, 12, 0xabcd);
    machine.sp_mem[imem + 9] = (0x12u << 26) | (4u << 21) | (12u << 16) |
                               (1u << 11) | (1u << 7);
    machine.sp_mem[imem + 10] = (0x12u << 26) | (0u << 21) | (13u << 16) |
                                (1u << 11) | (1u << 7);
    machine.sp_mem[imem + 11] = i_type(0x2b, 0, 13, 0x28);
    machine.sp_mem[imem + 12] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000020u, &value) && value == 0x00001234u);
    assert(n64_bus_read32(&machine, 0x04000024u, &value) && value == 0x00000003u);
    assert(n64_bus_read32(&machine, 0x04000028u, &value) && value == 0xffffabcdu);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    machine.sp_regs[4] = 0;
    machine.sp_regs[7] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    assert(n64_bus_write32(&machine, 0x00012340u, 0x11223344u));
    assert(n64_bus_write32(&machine, 0x00012344u, 0x55667788u));
    /* Program SP DMA through MTC0, read its result, and exercise semaphore semantics. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 0);
    machine.sp_mem[imem + 1] = i_type(0x0f, 0, 9, 1);
    machine.sp_mem[imem + 2] = i_type(0x0d, 9, 9, 0x2340);
    machine.sp_mem[imem + 3] = i_type(0x09, 0, 10, 7);
    machine.sp_mem[imem + 4] = (0x10u << 26) | (4u << 21) | (8u << 16) | (0u << 11);
    machine.sp_mem[imem + 5] = (0x10u << 26) | (4u << 21) | (9u << 16) | (1u << 11);
    machine.sp_mem[imem + 6] = (0x10u << 26) | (4u << 21) | (10u << 16) | (2u << 11);
    machine.sp_mem[imem + 7] = i_type(0x23, 0, 12, 0);
    machine.sp_mem[imem + 8] = i_type(0x2b, 0, 12, 0x20);
    machine.sp_mem[imem + 9] = i_type(0x23, 0, 13, 4);
    machine.sp_mem[imem + 10] = i_type(0x2b, 0, 13, 0x24);
    machine.sp_mem[imem + 11] = (0x10u << 26) | (14u << 16) | (7u << 11);
    machine.sp_mem[imem + 12] = (0x10u << 26) | (15u << 16) | (7u << 11);
    machine.sp_mem[imem + 13] = i_type(0x2b, 0, 14, 0x28);
    machine.sp_mem[imem + 14] = i_type(0x2b, 0, 15, 0x2c);
    machine.sp_mem[imem + 15] = (0x10u << 26) | (4u << 21) | (0u << 16) | (7u << 11);
    machine.sp_mem[imem + 16] = (0x10u << 26) | (16u << 16) | (7u << 11);
    machine.sp_mem[imem + 17] = i_type(0x2b, 0, 16, 0x30);
    machine.sp_mem[imem + 18] = 0x0000000du;
    for (unsigned i = 0; i < 24 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000020u, &value) && value == 0x11223344u);
    assert(n64_bus_read32(&machine, 0x04000024u, &value) && value == 0x55667788u);
    assert(n64_bus_read32(&machine, 0x04000028u, &value) && value == 0u);
    assert(n64_bus_read32(&machine, 0x0400002cu, &value) && value == 1u);
    assert(n64_bus_read32(&machine, 0x04000030u, &value) && value == 0u);
    assert(machine.sp_regs[7] == 1u);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    memset(machine.rdram, 0, machine.rdram_size);
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* REGIMM branch-likely forms execute the delay slot only when taken. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, -1);
    machine.sp_mem[imem + 1] = i_type(0x01, 8, 2, 2);  /* BLTZL -> PC 16. */
    machine.sp_mem[imem + 2] = i_type(0x09, 0, 9, 7);  /* Taken delay slot. */
    machine.sp_mem[imem + 3] = i_type(0x09, 0, 9, 99); /* Branch target skips. */
    machine.sp_mem[imem + 4] = i_type(0x09, 0, 10, 1);
    machine.sp_mem[imem + 5] = i_type(0x01, 8, 3, 2);  /* BGEZL not taken. */
    machine.sp_mem[imem + 6] = i_type(0x09, 0, 11, 99); /* Annulled. */
    machine.sp_mem[imem + 7] = i_type(0x2b, 0, 9, 0);
    machine.sp_mem[imem + 8] = i_type(0x2b, 0, 10, 4);
    machine.sp_mem[imem + 9] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000000u, &value) && value == 7u);
    assert(n64_bus_read32(&machine, 0x04000004u, &value) && value == 1u);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    memset(machine.rdram, 0, machine.rdram_size);
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* BLTZALL not taken annuls its slot; BGEZALL links only when taken. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 1);
    machine.sp_mem[imem + 1] = i_type(0x01, 8, 18, 2); /* BLTZALL, not taken. */
    machine.sp_mem[imem + 2] = i_type(0x09, 0, 9, 99); /* Annulled. */
    machine.sp_mem[imem + 3] = i_type(0x01, 8, 19, 2); /* BGEZALL -> PC 24. */
    machine.sp_mem[imem + 4] = i_type(0x09, 0, 9, 5);  /* Link delay slot. */
    machine.sp_mem[imem + 5] = i_type(0x09, 0, 9, 99); /* Skipped. */
    machine.sp_mem[imem + 6] = i_type(0x2b, 0, 31, 8);
    machine.sp_mem[imem + 7] = i_type(0x2b, 0, 9, 12);
    machine.sp_mem[imem + 8] = 0x0000000du;
    for (unsigned i = 0; i < 16 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000008u, &value) && value == 20u);
    assert(n64_bus_read32(&machine, 0x0400000cu, &value) && value == 5u);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    machine.sp_regs[4] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* COP2 condition branches use VCC and preserve normal delay-slot rules.
     * CTC2 writes VCC[0], BC2T takes the branch, then BC2TL annuls its slot
     * after VCC is cleared. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 1);
    machine.sp_mem[imem + 1] = (0x12u << 26) | (6u << 21) | (8u << 16) | (1u << 11); /* CTC2 VCC. */
    machine.sp_mem[imem + 2] = (0x12u << 26) | (8u << 21) | (1u << 16) | 2u; /* BC2T -> PC 20. */
    machine.sp_mem[imem + 3] = i_type(0x09, 0, 9, 7);  /* Taken delay slot. */
    machine.sp_mem[imem + 4] = i_type(0x09, 0, 9, 99); /* Skipped. */
    machine.sp_mem[imem + 5] = i_type(0x09, 0, 8, 0);
    machine.sp_mem[imem + 6] = (0x12u << 26) | (6u << 21) | (8u << 16) | (1u << 11); /* Clear VCC. */
    machine.sp_mem[imem + 7] = (0x12u << 26) | (8u << 21) | (3u << 16) | 2u; /* BC2TL not taken. */
    machine.sp_mem[imem + 8] = i_type(0x09, 0, 10, 99); /* Annulled. */
    machine.sp_mem[imem + 9] = i_type(0x2b, 0, 9, 0);
    machine.sp_mem[imem + 10] = i_type(0x2b, 0, 10, 4);
    machine.sp_mem[imem + 11] = 0x0000000du;
    for (unsigned i = 0; i < 20 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000000u, &value) && value == 7u);
    assert(n64_bus_read32(&machine, 0x04000004u, &value) && value == 0u);

    n64_rsp_reset();
    memset(machine.sp_mem, 0, sizeof(machine.sp_mem));
    memset(machine.rdram, 0, machine.rdram_size);
    machine.sp_regs[4] = 0;
    machine.dpc_regs[3] = 0;
    machine.sp_task_pending = true;
    machine.sp_pc = 0;
    /* RSP COP0 registers 8..15 are the DPC bank. Exercise writes to
     * DPC_STATUS and readback through MFC0, as used by RSP-side RDP
     * submission code. */
    machine.sp_mem[imem + 0] = i_type(0x09, 0, 8, 8);
    machine.sp_mem[imem + 1] = (0x10u << 26) | (4u << 21) | (8u << 16) | (11u << 11); /* MTC0 DPC_STATUS. */
    machine.sp_mem[imem + 2] = (0x10u << 26) | (0u << 21) | (9u << 16) | (11u << 11); /* MFC0 DPC_STATUS. */
    machine.sp_mem[imem + 3] = i_type(0x09, 0, 10, 4);
    machine.sp_mem[imem + 4] = (0x10u << 26) | (4u << 21) | (10u << 16) | (11u << 11); /* Clear FREEZE. */
    machine.sp_mem[imem + 5] = (0x10u << 26) | (0u << 21) | (11u << 16) | (11u << 11);
    machine.sp_mem[imem + 6] = i_type(0x0f, 0, 12, 0);
    machine.sp_mem[imem + 7] = i_type(0x0d, 12, 12, 0x100);
    machine.sp_mem[imem + 8] = (0x10u << 26) | (4u << 21) | (12u << 16) | (8u << 11); /* DPC_START. */
    machine.sp_mem[imem + 9] = i_type(0x0f, 0, 13, 0);
    machine.sp_mem[imem + 10] = i_type(0x0d, 13, 13, 0x108);
    machine.sp_mem[imem + 11] = (0x10u << 26) | (4u << 21) | (13u << 16) | (9u << 11); /* DPC_END. */
    machine.sp_mem[imem + 12] = (0x10u << 26) | (0u << 21) | (14u << 16) | (10u << 11); /* DPC_CURRENT. */
    machine.sp_mem[imem + 13] = i_type(0x2b, 0, 9, 0);
    machine.sp_mem[imem + 14] = i_type(0x2b, 0, 11, 4);
    machine.sp_mem[imem + 15] = i_type(0x2b, 0, 14, 8);
    machine.sp_mem[imem + 16] = 0x0000000du;
    for (unsigned i = 0; i < 24 && !(machine.sp_regs[4] & 1u); i++)
        n64_rsp_run_pending(&machine, 1u);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);
    assert(n64_bus_read32(&machine, 0x04000000u, &value) && value == 0x02u);
    assert(n64_bus_read32(&machine, 0x04000004u, &value) && value == 0u);
    assert(n64_bus_read32(&machine, 0x04000008u, &value) && value == 0x100u);
    assert(machine.dpc_end_valid && machine.dpc_fetch_address == 0x100u);

    n64_rsp_reset();
    free(machine.rdram);
    return 0;
}
