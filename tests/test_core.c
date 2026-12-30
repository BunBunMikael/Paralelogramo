#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "machine.h"
#include "cpu.h"
#include "rom.h"

static void write_temp_rom(const uint8_t *bytes, size_t size, char path[64])
{
    snprintf(path, 64, "/tmp/paralelogramo-rom-XXXXXX");
    int fd = mkstemp(path);
    assert(fd >= 0);
    size_t offset = 0;
    while (offset < size) {
        ssize_t written = write(fd, bytes + offset, size - offset);
        assert(written > 0);
        offset += (size_t)written;
    }
    assert(close(fd) == 0);
}

static void encode_v64(const uint8_t *canonical, uint8_t *encoded, size_t size)
{
    for (size_t i = 0; i < size; i += 2) {
        encoded[i] = canonical[i + 1];
        encoded[i + 1] = canonical[i];
    }
}

static void encode_n64(const uint8_t *canonical, uint8_t *encoded, size_t size)
{
    for (size_t i = 0; i < size; i += 4) {
        encoded[i] = canonical[i + 3];
        encoded[i + 1] = canonical[i + 2];
        encoded[i + 2] = canonical[i + 1];
        encoded[i + 3] = canonical[i];
    }
}

static void test_rom_byte_orders(void)
{
    uint8_t canonical[0x80] = {0};
    uint8_t encoded[sizeof(canonical)];
    const uint8_t magic[] = {0x80, 0x37, 0x12, 0x40};
    memcpy(canonical, magic, sizeof(magic));
    memcpy(canonical + 0x20, "PARALELOGRAMO TEST", 18);
    canonical[0x3c] = 'N';
    canonical[0x3d] = 'T';
    canonical[0x3e] = 'E';

    for (int order = 0; order < 3; order++) {
        if (order == 0)
            memcpy(encoded, canonical, sizeof(encoded));
        else if (order == 1)
            encode_v64(canonical, encoded, sizeof(encoded));
        else
            encode_n64(canonical, encoded, sizeof(encoded));

        char path[64];
        write_temp_rom(encoded, sizeof(encoded), path);
        RomImage rom = {0};
        assert(rom_load(&rom, path));
        assert(rom.size == sizeof(canonical));
        assert(memcmp(rom.data, canonical, sizeof(canonical)) == 0);
        assert(strcmp(rom.title, "PARALELOGRAMO TEST  ") == 0);
        assert(rom.cartridge_id == 0x4e54);
        assert(rom.country_code == 'E');
        assert(rom.source_order == (RomByteOrder)order);
        rom_unload(&rom);
        unlink(path);
    }
}

static void test_machine_bus_and_mi(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));

    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    assert(machine.rdram_size == N64_RDRAM_BASE_SIZE);
    assert(n64_bus_write32(&machine, 0x80000000u, 0x12345678u));
    uint32_t word = 0;
    assert(n64_bus_read32(&machine, 0xa0000000u, &word));
    assert(word == 0x12345678u);
    /* Expansion Pak space must remain unmapped until its hardware is present. */
    assert(!n64_bus_write32(&machine, 0x80400000u, 0x89abcdefu));
    assert(!n64_bus_read32(&machine, 0xa0400000u, &word));
    assert(machine.rdram_present_mask == 0x03u);
    assert(n64_bus_read32(&machine, N64_CART_ROM_BASE, &word));
    assert(word == 0x80371240u);
    assert(n64_bus_read32(&machine, 0xb0000000u, &word));
    assert(word == 0x80371240u);
    assert(!n64_bus_write8(&machine, N64_CART_ROM_BASE, 0));
    /* SRAM starts erased and supports CPU and PI DMA transactions. */
    uint32_t save_word = 0;
    assert(n64_bus_read32(&machine, N64_SRAM_BASE, &save_word) && save_word == 0xffffffffu);
    assert(n64_bus_write32(&machine, N64_SRAM_BASE, 0x12345678u));
    assert(n64_bus_read32(&machine, N64_SRAM_BASE, &save_word) && save_word == 0x12345678u);
    assert(n64_bus_write32(&machine, 0x80000200u, 0xa1b2c3d4u));
    assert(n64_bus_write32(&machine, 0x04600000u, 0x200u));
    assert(n64_bus_write32(&machine, 0x04600004u, N64_SRAM_BASE));
    assert(n64_bus_write32(&machine, 0x0460000cu, 3u));
    assert(machine.pi_dma.active);
    n64_machine_advance_cycles(&machine, (uint32_t)machine.pi_dma.cycles_remaining + 1u);
    assert(n64_bus_read32(&machine, N64_SRAM_BASE, &save_word) && save_word == 0xa1b2c3d4u);
    assert(n64_bus_write32(&machine, N64_SRAM_BASE + 4u, 0x55667788u));
    assert(n64_bus_write32(&machine, 0x04600000u, 0x204u));
    assert(n64_bus_write32(&machine, 0x04600004u, N64_SRAM_BASE + 4u));
    assert(n64_bus_write32(&machine, 0x04600008u, 3u));
    assert(machine.pi_dma.active);
    n64_machine_advance_cycles(&machine, (uint32_t)machine.pi_dma.cycles_remaining + 1u);
    assert(n64_bus_read32(&machine, 0x80000204u, &save_word) && save_word == 0x55667788u);
    assert(n64_bus_read32(&machine, 0x04300000u, &word) && word == 0x80u);
    assert(n64_bus_read32(&machine, 0x04300004u, &word) && word == 0x01010101u);
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000002u));
    n64_machine_raise_interrupt(&machine, N64_MI_INTR_SP);
    assert(n64_bus_read32(&machine, 0x04300008u, &word) && word == N64_MI_INTR_SP);
    assert(n64_machine_cpu_interrupt_pending(&machine));
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000001u));
    assert(!n64_machine_cpu_interrupt_pending(&machine));
    n64_machine_clear_interrupt(&machine, N64_MI_INTR_SP);

    /* Cartridge EEPROM lives on Joybus channel 4, not a controller port. */
    for (unsigned channel = 0; channel < 4u; channel++)
        machine.joy_skip[channel] = true;
    machine.joy_skip[4] = false;
    machine.joy_reset[4] = false;
    machine.joy_address[4] = 0u;
    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 1u; machine.pif_ram[1] = 3u; machine.pif_ram[2] = 0x00u;
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800004u, N64_PIF_BASE));
    n64_machine_advance_cycles(&machine, 0x900u);
    uint8_t eeprom_status[3];
    assert(n64_bus_read8(&machine, 0x303u, &eeprom_status[0]));
    assert(n64_bus_read8(&machine, 0x304u, &eeprom_status[1]));
    assert(n64_bus_read8(&machine, 0x305u, &eeprom_status[2]));
    assert(eeprom_status[0] == 0x00u && eeprom_status[1] == 0xc0u && eeprom_status[2] == 0x00u);

    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 10u; machine.pif_ram[1] = 1u;
    machine.pif_ram[2] = 0x05u; machine.pif_ram[3] = 7u;
    for (unsigned i = 0; i < 8u; i++)
        machine.pif_ram[4u + i] = (uint8_t)(0x30u + i);
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800004u, N64_PIF_BASE));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(machine.eeprom_busy_cycles != 0u);

    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 1u; machine.pif_ram[1] = 3u; machine.pif_ram[2] = 0x00u;
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800004u, N64_PIF_BASE));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(n64_bus_read8(&machine, 0x305u, &eeprom_status[2]));
    assert(eeprom_status[2] == 0x80u);

    n64_machine_advance_cycles(&machine, N64_EEPROM_WRITE_CYCLES);
    assert(machine.eeprom_busy_cycles == 0u);
    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 2u; machine.pif_ram[1] = 8u;
    machine.pif_ram[2] = 0x04u; machine.pif_ram[3] = 7u;
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800004u, N64_PIF_BASE));
    n64_machine_advance_cycles(&machine, 0x900u);
    for (unsigned i = 0; i < 8u; i++) {
        uint8_t byte = 0;
        assert(n64_bus_read8(&machine, 0x304u + i, &byte));
        assert(byte == (uint8_t)(0x30u + i));
    }

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}


extern unsigned test_rdp_enqueue_calls;
extern unsigned test_rdp_enqueued_words;
extern unsigned test_rdp_last_enqueue_words;
extern unsigned test_rdp_begin_frame_calls;
extern unsigned test_rdp_sync_calls;
extern void test_rdp_reset_counters(void);


 
static void test_rdp_xbus_and_triangle_command_ingestion(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    machine.rdp_backend = (void *)(uintptr_t)1u;

    /* Triangle command 0x08 is four 64-bit words (eight uint32_t words). */
    machine.rdram[0x200] = 0x08u;
    test_rdp_reset_counters();
    assert(n64_bus_write32(&machine, N64_DPC_BASE, 0x200u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 4u, 0x220u));
    assert(test_rdp_enqueue_calls == 1u);
    assert(test_rdp_last_enqueue_words == 8u);

    /* XBUS mode sources the same command stream from SP DMEM. */
    assert(n64_bus_write32(&machine, N64_SP_MEM_BASE, 0x37000000u));
    assert(n64_bus_write32(&machine, N64_SP_MEM_BASE + 4u, 0u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 0x0cu, 2u));
    test_rdp_reset_counters();
    assert(n64_bus_write32(&machine, N64_DPC_BASE, 0u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 4u, 8u));
    assert(test_rdp_enqueue_calls == 1u);
    assert(test_rdp_last_enqueue_words == 2u);
    assert(machine.rdp_commands_processed == 1u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_dpc_start_end_latching(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* FREEZE preserves the pending address pair while software programs it. */
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 0x0cu, 0x08u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE, 0x200u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 4u, 0x220u));
    assert(machine.dpc_regs[0] == 0x200u);
    assert(machine.dpc_regs[1] == 0x220u);
    assert(machine.dpc_regs[2] == 0x200u);
    assert(machine.dpc_end_valid);

    /* A second START cannot replace the active END-delimited list. */
    assert(n64_bus_write32(&machine, N64_DPC_BASE, 0x300u));
    assert(machine.dpc_regs[0] == 0x200u);
    assert(machine.dpc_fetch_address == 0x200u);

    /* Resume, then the list's end is retired and END_VALID drops. */
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 0x0cu, 0x04u));
    n64_machine_advance_cycles(&machine, 128u);
    assert(!machine.dpc_end_valid);
    assert(machine.dpc_regs[2] == 0x220u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vi_frame_context_rotation(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    machine.rdp_backend = (void *)(uintptr_t)1u;
    test_rdp_reset_counters();

    /* Reach the terminal half-line and cross the VI field boundary. */
    machine.vi_regs[4] = machine.vi_regs[6] & 0x3ffu;
    machine.vi_cycle_accumulator = machine.vi_cycles_per_line - 1u;
    n64_machine_advance_cycles(&machine, 1u);
    assert(machine.vi_frame_count == 1u);
    assert(test_rdp_begin_frame_calls == 1u);

    /* Advancing within the next field must not rotate another context. */
    n64_machine_advance_cycles(&machine, machine.vi_cycles_per_line);
    assert(machine.vi_frame_count == 1u);
    assert(test_rdp_begin_frame_calls == 1u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_rdp_command_lengths_and_large_display_lists(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    machine.rdp_backend = (void *)(uintptr_t)1u;

    /* SET_TILE is one 64-bit word; TEX_RECT is two; SET_FOG_COLOR is one. */
    assert(n64_bus_write32(&machine, 0x100u, 0x32000000u));
    assert(n64_bus_write32(&machine, 0x104u, 0u));
    assert(n64_bus_write32(&machine, 0x108u, 0x24000000u));
    assert(n64_bus_write32(&machine, 0x10cu, 0u));
    assert(n64_bus_write32(&machine, 0x110u, 0u));
    assert(n64_bus_write32(&machine, 0x114u, 0u));
    assert(n64_bus_write32(&machine, 0x118u, 0x37000000u));
    assert(n64_bus_write32(&machine, 0x11cu, 0u));

    test_rdp_reset_counters();
    assert(n64_bus_write32(&machine, N64_DPC_BASE, 0x100u));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 4u, 0x120u));
    assert(test_rdp_enqueue_calls == 3u);
    assert(test_rdp_enqueued_words == 8u);
    assert(test_rdp_last_enqueue_words == 2u);
    assert(machine.rdp_commands_processed == 3u);

    /* More than the fixed queue capacity must be streamed, not stalled. */
    const uint32_t command_count = 0x8001u;
    const uint32_t list_start = 0x1000u;
    for (uint32_t i = 0; i < command_count; i++) {
        assert(n64_bus_write32(&machine, list_start + i * 8u, 0x37000000u));
        assert(n64_bus_write32(&machine, list_start + i * 8u + 4u, 0u));
    }
    test_rdp_reset_counters();
    assert(n64_bus_write32(&machine, N64_DPC_BASE, list_start));
    assert(n64_bus_write32(&machine, N64_DPC_BASE + 4u,
                           list_start + command_count * 8u));
    assert(test_rdp_enqueue_calls == command_count);
    assert(test_rdp_enqueued_words == command_count * 2u);
    assert(machine.rdp_queue_size == 0u);
    assert(machine.dpc_regs[2] == list_start + command_count * 8u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_pi_cartridge_dma(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    for (unsigned i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)i;
    bytes[0] = 0x80; bytes[1] = 0x37; bytes[2] = 0x12; bytes[3] = 0x40;

    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* Program a zero-wait-state PI domain and submit a timed 16-byte ROM DMA. */
    assert(n64_bus_write32(&machine, 0x04600014u, 0u));
    assert(n64_bus_write32(&machine, 0x04600018u, 0u));
    assert(n64_bus_write32(&machine, 0x0460001cu, 0u));
    assert(n64_bus_write32(&machine, 0x04600020u, 0u));
    assert(n64_bus_write32(&machine, 0x04600000u, 0x100u));
    assert(n64_bus_write32(&machine, 0x04600004u, N64_CART_ROM_BASE));
    assert(n64_bus_write32(&machine, 0x04600008u, 15u));
    assert(machine.pi_dma.active);
    assert((machine.pi_regs[4] & 1u) != 0);
    n64_machine_advance_cycles(&machine, 19u);
    assert(machine.pi_dma.active);
    assert(n64_bus_read32(&machine, 0x100u, &(uint32_t){0u}));
    uint32_t before_dma = 0xffffffffu;
    assert(n64_bus_read32(&machine, 0x100u, &before_dma));
    assert(before_dma == 0u);
    n64_machine_advance_cycles(&machine, 1u);
    assert(!machine.pi_dma.active);
    assert((machine.pi_regs[4] & 1u) == 0);
    for (unsigned i = 0; i < 4; i++) {
        uint32_t word = 0;
        assert(n64_bus_read32(&machine, 0x100u + i * 4u, &word));
        assert(word == ((uint32_t)bytes[i * 4] << 24 |
                        (uint32_t)bytes[i * 4 + 1] << 16 |
                        (uint32_t)bytes[i * 4 + 2] << 8 |
                        bytes[i * 4 + 3]));
    }
    assert(machine.mi_intr & N64_MI_INTR_PI);
    assert(machine.pi_regs[4] & 0x08u);
    assert(n64_bus_write32(&machine, 0x04600010u, 2u));
    assert(!(machine.mi_intr & N64_MI_INTR_PI));

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_sp_and_si_dma(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write32(&machine, 0x200u, 0x11223344u));
    assert(n64_bus_write32(&machine, 0x204u, 0x55667788u));
    assert(n64_bus_write32(&machine, 0x04040000u, 0u));
    assert(n64_bus_write32(&machine, 0x04040004u, 0x200u));
    assert(n64_bus_write32(&machine, 0x04040008u, 7u));
    uint32_t word = 0;
    assert(machine.sp_dma_count == 1u);
    assert(machine.sp_regs[4] & 0x04u);
    assert(n64_bus_read32(&machine, 0x04000000u, &word) && word == 0u);
    n64_machine_advance_cycles(&machine, 1u);
    assert(machine.sp_dma_count == 1u);
    n64_machine_advance_cycles(&machine, 1u);
    assert(machine.sp_dma_count == 0u);
    assert(n64_bus_read32(&machine, 0x04000000u, &word) && word == 0x11223344u);
    assert(n64_bus_read32(&machine, 0x04000004u, &word) && word == 0x55667788u);

    assert(n64_bus_write32(&machine, 0x300u, 0xaabbccddu));
    assert(n64_bus_write32(&machine, 0x304u, 0x01020304u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800010u, 0x1fc007c0u));
    uint32_t si_status = 0;
    assert(n64_bus_read32(&machine, 0x04800018u, &si_status));
    assert(si_status & 1u);
    assert(!(machine.mi_intr & N64_MI_INTR_SI));
    n64_machine_advance_cycles(&machine, 0x8ffu);
    assert(machine.si_dma.active);
    assert(n64_bus_read32(&machine, 0x1fc007c0u, &word) && word == 0u);
    n64_machine_advance_cycles(&machine, 1u);
    assert(!machine.si_dma.active);
    assert(n64_bus_read32(&machine, 0x1fc007c0u, &word) && word == 0xaabbccddu);
    assert(machine.mi_intr & N64_MI_INTR_SI);
    assert(n64_bus_read32(&machine, 0x04800018u, &si_status));
    assert((si_status & 0x1001u) == 0x1000u);
    assert(n64_bus_write32(&machine, 0x04800018u, 0u));
    assert(!(machine.mi_intr & N64_MI_INTR_SI));

    assert(n64_bus_write32(&machine, 0x04800000u, 0x400u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    assert(machine.si_dma.active);
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(n64_bus_read32(&machine, 0x400u, &word) && word == 0xaabbccddu);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vi_and_ai_timing(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write32(&machine, 0x0440000cu, 4u)); /* VI_INTR half-line */
    n64_machine_advance_cycles(&machine, 2u * 5960u);
    assert(machine.mi_intr & N64_MI_INTR_VI);

    n64_machine_clear_interrupt(&machine, N64_MI_INTR_VI);
    assert(n64_bus_write32(&machine, 0x04500010u, 7u)); /* AI_DACRATE */
    assert(n64_bus_write32(&machine, 0x04500000u, 0x1000u));
    assert(n64_bus_write32(&machine, 0x04500004u, 16u)); /* four stereo samples */
    uint32_t status = 0;
    assert(n64_bus_read32(&machine, 0x0450000cu, &status) && (status & 1u));
    n64_machine_advance_cycles(&machine, 61u);
    assert(machine.ai_regs[1] == 4u); /* One stereo sample remains. */
    assert(!(machine.mi_intr & N64_MI_INTR_AI));
    n64_machine_advance_cycles(&machine, 1u);
    assert(machine.mi_intr & N64_MI_INTR_AI);
    assert(machine.ai_regs[1] == 0u);
    assert(n64_bus_read32(&machine, 0x0450000cu, &status) && status == 0u);


    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}


static uint32_t enc_i(unsigned op, unsigned rs, unsigned rt, int imm)
{
    return (op << 26) | (rs << 21) | (rt << 16) | ((uint16_t)imm);
}

static uint32_t enc_r(unsigned rs, unsigned rt, unsigned rd, unsigned fn)
{
    return (rs << 21) | (rt << 16) | (rd << 11) | fn;
}

static void test_vi_pal_and_interlaced_timing(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    rom.country_code = 'D'; /* PAL */
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    assert(machine.vi_cycles_per_line == 6000u);
    assert(machine.vi_regs[6] == 625u);
    assert(n64_bus_write32(&machine, 0x0440000cu, 2u));
    n64_machine_advance_cycles(&machine, 6000u);
    assert(machine.vi_regs[4] == 2u);
    assert(machine.mi_intr & N64_MI_INTR_VI);

    n64_machine_clear_interrupt(&machine, N64_MI_INTR_VI);
    machine.vi_regs[0] = 0x40u; /* Interlaced/serrate. */
    machine.vi_regs[6] = 624u;  /* 625 half-lines per interlaced frame. */
    machine.vi_regs[4] = 0u;
    n64_machine_advance_cycles(&machine, 313u * 6000u);
    assert(machine.vi_regs[4] == 1u); /* Next field starts at half-line one. */

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_wait_and_interrupt_wakeup(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t wait = (0x10u << 26) | (16u << 21) | 0x20u;
    const uint32_t after_wait = enc_i(0x09, 0, 8, 1);
    assert(n64_bus_write32(&machine, 0x100u, wait));
    assert(n64_bus_write32(&machine, 0x104u, after_wait));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.cp0[12] |= 1u | (1u << 10); /* IE and the VI interrupt mask. */

    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.waiting);
    assert(cpu.pc == 0xffffffff80000104ull);
    assert(cpu.instructions == 1u);

    uint64_t cycles_before_wait = machine.cycles;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.waiting);
    assert(machine.cycles == cycles_before_wait + 1u);
    assert(cpu.instructions == 1u);
    assert(cpu.gpr[8] == 0u);

    machine.mi_mask |= N64_MI_INTR_VI;
    machine.mi_intr |= N64_MI_INTR_VI;
    assert(!n64_cpu_step(&cpu, &machine));
    assert(!cpu.waiting);
    assert(cpu.pc == 0xffffffff80000180ull);
    assert(cpu.cp0[12] & 2u); /* EXL set by interrupt exception entry. */
    assert(cpu.instructions == 1u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_integer_execution(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* Program at KSEG0: t0=5, t1=7, t2=t0+t1, store/load t2. */
    const uint32_t program[] = {
        enc_i(0x09,0,8,5), enc_i(0x09,0,9,7),
        enc_r(8,9,10,0x21), enc_i(0x2b,12,10,0),
        enc_i(0x23,12,11,0), 0
    };
    for (unsigned i=0;i<sizeof(program)/sizeof(program[0]);i++)
        assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull;
    cpu.next_pc=cpu.pc+4;
    cpu.gpr[12]=0xffffffff80000200ull;
    n64_cpu_run(&cpu,&machine,5);
    assert(cpu.gpr[8]==5);
    assert(cpu.gpr[9]==7);
    assert(cpu.gpr[10]==12);
    assert(cpu.gpr[11]==12);
    assert(cpu.instructions==5);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}



static void test_vr4300_64bit_arithmetic_and_lld_scd(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    assert(n64_bus_write64(&machine,0x300u,0x1122334455667788ull));
    const uint32_t program[] = {
        enc_i(0x0f,0,8,0x7fff),             /* t0 = 0x7fff0000 */
        enc_i(0x0d,8,8,0xffff),             /* t0 = 0x7fffffff */
        enc_i(0x09,0,9,1),                  /* t1 = 1 */
        enc_r(8,9,10,0x2c),                 /* DADD t2,t0,t1 (no overflow) */
        enc_r(8,9,11,0x2e),                 /* DSUB t3,t0,t1 */
        enc_i(0x34,13,12,0),                    /* LLD t4,0(t5) */
        enc_i(0x3c,13,12,0)                 /* SCD t4,0(t5) */
    };
    for(unsigned i=0;i<7;i++) assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));
    N64Cpu cpu; n64_cpu_reset(&cpu); cpu.pc=0xffffffff80000100ull;cpu.next_pc=cpu.pc+4;
    cpu.gpr[13]=0xffffffff80000300ull;
    n64_cpu_run(&cpu,&machine,7);
    assert(cpu.gpr[10]==0x80000000ull);
    assert(cpu.gpr[11]==0x7ffffffeull);
    assert(cpu.gpr[12]==1u);
    uint64_t stored=0; assert(n64_bus_read64(&machine,0x300u,&stored));
    assert(stored==0x1122334455667788ull);
    n64_machine_destroy(&machine);rom_unload(&rom);unlink(path);
}


static void test_vr4300_ll_sc_dma_and_store_invalidation(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    assert(n64_bus_write32(&machine, 0x300u, 0x11223344u));
    assert(n64_bus_write32(&machine, 0x304u, 0x55667788u));

    const uint32_t program[] = {
        enc_i(0x30, 8, 9, 0),      /* LL t1,0(t0) */
        enc_i(0x2b, 8, 0, 4),      /* SW zero,4(t0): same reservation granule */
        enc_i(0x38, 8, 9, 0)       /* SC t1,0(t0) must fail */
    };
    for (unsigned i = 0; i < 3; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0xffffffff80000300ull;
    n64_cpu_run(&cpu, &machine, 3u);
    assert(cpu.gpr[9] == 0u);
    uint32_t word = 0;
    assert(n64_bus_read32(&machine, 0x300u, &word) && word == 0x11223344u);
    assert(n64_bus_read32(&machine, 0x304u, &word) && word == 0u);

    /* SP DMA writes to RDRAM must invalidate an outstanding LL reservation. */
    machine.sp_mem[0] = 0xaabbccddu;
    machine.sp_regs[0] = 0;
    machine.sp_regs[1] = 0x300u;
    const uint32_t dma_program[] = {
        enc_i(0x30, 8, 9, 0),      /* LL t1,0(t0) */
        enc_i(0x38, 8, 9, 0)       /* SC t1,0(t0) */
    };
    for (unsigned i = 0; i < 2; i++)
        assert(n64_bus_write32(&machine, 0x120u + i * 4u, dma_program[i]));
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000120ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0xffffffff80000300ull;
    assert(n64_cpu_step(&cpu, &machine));
    assert(n64_bus_write32(&machine, 0x0404000cu, 7u)); /* SP_WR_LEN: 8-byte DMA */
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0u);
    assert(n64_bus_read32(&machine, 0x300u, &word) && word == 0xaabbccddu);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_ll_sc_exact_address_reservation(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    assert(n64_bus_write32(&machine,0x300u,0x11223344u));
    const uint32_t program[] = {
        enc_i(0x30,8,9,0),           /* ll t1,0(t0) */
        enc_i(0x09,0,10,0x5566),     /* t2 = replacement */
        enc_i(0x38,8,10,0),          /* sc t2,0(t0) */
        enc_i(0x30,8,11,0),          /* ll t3,0(t0) */
        enc_i(0x09,0,12,0x7788),     /* t4 = replacement */
        enc_i(0x38,8,12,4)           /* sc t4,4(t0), must fail */
    };
    for(unsigned i=0;i<6;i++) assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));
    N64Cpu cpu; n64_cpu_reset(&cpu); cpu.pc=0xffffffff80000100ull;cpu.next_pc=cpu.pc+4;
    cpu.gpr[8]=0xffffffff80000300ull;
    n64_cpu_run(&cpu,&machine,6);
    assert(cpu.gpr[10]==1u);
    assert(cpu.gpr[12]==0u);
    uint32_t word=0; assert(n64_bus_read32(&machine,0x300u,&word)&&word==0x5566u);
    n64_machine_destroy(&machine);rom_unload(&rom);unlink(path);
}


static void test_vr4300_variable_doubleword_shifts(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    const uint32_t program[] = {
        enc_i(0x0f,0,8,0x1234),                 /* t0 = 0x12340000 */
        enc_i(0x0d,8,8,0x5678),                 /* t0 = 0x12345678 */
        enc_i(0x09,0,9,4),                     /* t1 = shift count */
        enc_r(9,8,10,0x14),                    /* dsllv t2,t0,t1 */
        enc_r(9,10,11,0x16),                   /* dsrlv t3,t2,t1 */
        enc_i(0x09,0,12,-1),                   /* t4 = -1 */
        enc_r(9,12,13,0x17)                    /* dsrav t5,t4,t1 */
    };
    for(unsigned i=0;i<7;i++) assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));
    N64Cpu cpu; n64_cpu_reset(&cpu); cpu.pc=0xffffffff80000100ull;cpu.next_pc=cpu.pc+4;
    n64_cpu_run(&cpu,&machine,7);
    assert(cpu.gpr[10]==0x123456780ull);
    assert(cpu.gpr[11]==0x12345678ull);
    assert(cpu.gpr[13]==UINT64_MAX);
    n64_machine_destroy(&machine);rom_unload(&rom);unlink(path);
}


static void test_vr4300_tlb_refill_and_invalid_vectors(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    const uint32_t load = enc_i(0x23,8,9,0);
    assert(n64_bus_write32(&machine,0x100u,load));

    N64Cpu cpu; n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    cpu.gpr[8]=0x00400000u; /* No matching TLB entry: refill exception. */
    assert(!n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffff80000000ull);
    assert(((cpu.cp0[13]>>2)&31u)==2u);
    assert(cpu.cp0[8]==0x00400000u);
    assert((cpu.cp0[10]&0xffffe0ffu)==0x00400000u);
    assert((cpu.cp0[4]&0x007ffff0u)==((0x00400000u>>9)&0x007ffff0u));
    assert((cpu.cp0[20]&0x7ffffff0u)==((0x00400000u>>9)&0x7ffffff0u));

    /* EXL already set suppresses the refill vector even on a true miss. */
    n64_cpu_reset(&cpu);
    cpu.cp0[12] |= 2u;
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    cpu.gpr[8]=0x00400000u;
    assert(!n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffff80000180ull);

    /* A matching VPN with V=0 is TLB-invalid, not a refill miss. */
    n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    cpu.gpr[8]=0x00400000u;
    cpu.tlb[3].entry_hi=0x00400000u;
    cpu.tlb[3].entry_lo0=0u;
    cpu.tlb[3].entry_lo1=0u;
    assert(!n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffff80000180ull);
    assert(((cpu.cp0[13]>>2)&31u)==2u);

    /* BEV selects the boot exception vectors for both paths. */
    n64_cpu_reset(&cpu);
    cpu.cp0[12] |= 1ull<<22;
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    cpu.gpr[8]=0x00400000u;
    assert(!n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffffbfc00200ull);

    n64_machine_destroy(&machine); rom_unload(&rom); unlink(path);
}


static void test_vr4300_eret_error_level_and_exception_level(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    const uint32_t eret=0x42000018u;
    assert(n64_bus_write32(&machine,0x100u,eret));
    N64Cpu cpu; n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull;cpu.next_pc=cpu.pc+4;
    cpu.cp0[12]|=(1ull<<2)|(1ull<<1);
    cpu.cp0[30]=0xffffffff80002000ull;
    assert(n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffff80002000ull);
    assert(!(cpu.cp0[12]&(1ull<<2)));
    assert(cpu.cp0[12]&(1ull<<1)); /* ERL return does not clear EXL. */

    cpu.pc=0xffffffff80000100ull;cpu.next_pc=cpu.pc+4;
    cpu.cp0[12]&=~(1ull<<2);
    cpu.cp0[12]|=1ull<<1;
    cpu.cp0[14]=0xffffffff80003000ull;
    assert(n64_cpu_step(&cpu,&machine));
    assert(cpu.pc==0xffffffff80003000ull);
    assert(!(cpu.cp0[12]&(1ull<<1)));
    n64_machine_destroy(&machine);rom_unload(&rom);unlink(path);
}


static void test_vr4300_cop1_register_transfers(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    assert(n64_bus_write32(&machine,0x300u,0x3f800000u));
    const uint32_t program[]={
        enc_i(0x31,8,2,0),
        (0x11u<<26)|(9u<<16)|(2u<<11),
        (0x11u<<26)|(4u<<21)|(9u<<16)|(3u<<11),
        enc_i(0x39,8,3,4)
    };
    for(unsigned i=0;i<4;i++) assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));
    N64Cpu cpu; n64_cpu_reset(&cpu); cpu.cp0[12]|=1ull<<29;
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    cpu.gpr[8]=0xffffffff80000300ull;
    n64_cpu_run(&cpu,&machine,4);
    assert((uint32_t)cpu.fpr[2]==0x3f800000u);
    assert(cpu.gpr[9]==0x000000003f800000ull);
    uint32_t word=0; assert(n64_bus_read32(&machine,0x304u,&word)&&word==0x3f800000u);
    n64_machine_destroy(&machine); rom_unload(&rom); unlink(path);
}


static void test_vr4300_cop1x_fused_arithmetic(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    const uint32_t program[] = {
        (0x13u << 26) | (1u << 21) | (2u << 16) | (3u << 11) | (4u << 6) | 0x20u,
        (0x13u << 26) | (5u << 21) | (6u << 16) | (7u << 11) | (8u << 6) | 0x29u,
        (0x13u << 26) | (1u << 21) | (2u << 16) | (3u << 11) | (9u << 6) | 0x0fu
    };
    for (unsigned i = 0; i < 3; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.cp0[12] |= (1ull << 29) | (1ull << 26);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.fpr[1] = 0x40000000u;
    cpu.fpr[2] = 0x40400000u;
    cpu.fpr[3] = 0x40800000u;
    cpu.fpr[5] = 0x4000000000000000ull;
    cpu.fpr[6] = 0x4008000000000000ull;
    cpu.fpr[7] = 0x4010000000000000ull;
    n64_cpu_run(&cpu, &machine, 3u);
    assert((uint32_t)cpu.fpr[4] == 0x41400000u);
    assert(cpu.fpr[8] == 0x4000000000000000ull);
    assert(cpu.fpr[9] == 0u);
    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_cop1_single_precision_arithmetic(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t program[] = {
        enc_i(0x0f, 0, 8, 0x3fc0), /* 1.5f */
        enc_i(0x0f, 0, 9, 0x4010), /* 2.25f */
        (0x11u << 26) | (4u << 21) | (8u << 16) | (1u << 11),
        (0x11u << 26) | (4u << 21) | (9u << 16) | (2u << 11),
        (0x11u << 26) | (16u << 21) | (2u << 16) | (1u << 11) | (3u << 6),
        (0x11u << 26) | (10u << 16) | (3u << 11)
    };
    for (unsigned i = 0; i < 6; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.cp0[12] |= 1ull << 29;
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    n64_cpu_run(&cpu, &machine, 6u);
    assert((uint32_t)cpu.gpr[10] == 0x40700000u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_cop1_fr0_pairing(void)
{
    uint8_t bytes[0x80] = {0x80,0x37,0x12,0x40};
    char path[64]; write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0}; assert(rom_load(&rom,path));
    N64Machine machine={0}; assert(n64_machine_init(&machine,&rom));
    const uint32_t program[] = {
        enc_i(0x09,0,8,0x1234),
        (0x11u<<26)|(4u<<21)|(8u<<16)|(3u<<11), /* mtc1 t0,f3 */
        (0x11u<<26)|(0u<<21)|(9u<<16)|(3u<<11), /* mfc1 t1,f3 */
        (0x11u<<26)|(5u<<21)|(8u<<16)|(5u<<11), /* dmtc1 t0,f5 */
        (0x11u<<26)|(1u<<21)|(10u<<16)|(5u<<11) /* dmfc1 t2,f5 */
    };
    for(unsigned i=0;i<5;i++) assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));
    N64Cpu cpu; n64_cpu_reset(&cpu);
    cpu.cp0[12] |= 1ull<<29;
    cpu.cp0[12] &= ~(1ull<<26); /* FR=0: odd single maps to high word of even pair. */
    cpu.pc=0xffffffff80000100ull; cpu.next_pc=cpu.pc+4u;
    n64_cpu_run(&cpu,&machine,5);
    assert(cpu.fpr[2]==0x0000123400000000ull);
    assert(cpu.gpr[9]==0x1234u);
    assert(cpu.fpr[4]==0x00001234ull); /* DMTC1 f5 aliases even pair f4. */
    assert(cpu.gpr[10]==0x00001234ull);
    n64_machine_destroy(&machine); rom_unload(&rom); unlink(path);
}






static void test_vr4300_regimm_delay_slot_and_likely(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[1] = 0u;
    uint32_t bltz_not_taken = (0x01u << 26) | (1u << 21) | 1u;
    assert(n64_bus_write32(&machine, 0x100u, bltz_not_taken));
    assert(n64_bus_write32(&machine, 0x104u, 0x0000000cu));
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.delay_slot && cpu.branch_pc == 0xffffffff80000100ull);
    assert(!n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[14] == 0xffffffff80000100ull);
    assert(cpu.cp0[13] & (1ull << 31));

    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[1] = 0u;
    uint32_t bltzl_not_taken = (0x01u << 26) | (1u << 21) | (2u << 16) | 1u;
    uint32_t addiu_r2_9 = (0x09u << 26) | (2u << 16) | 9u;
    uint32_t addiu_r3_7 = (0x09u << 26) | (3u << 16) | 7u;
    assert(n64_bus_write32(&machine, 0x100u, bltzl_not_taken));
    assert(n64_bus_write32(&machine, 0x104u, addiu_r2_9));
    assert(n64_bus_write32(&machine, 0x108u, addiu_r3_7));
    assert(n64_cpu_step(&cpu, &machine));
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[2] == 0u && cpu.gpr[3] == 7u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_cp0_transfer_and_timer(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    uint32_t mfc0_t0_prid = (0x10u << 26) | (0u << 21) | (8u << 16) | (15u << 11);
    uint32_t dmfc0_t1_epc = (0x10u << 26) | (1u << 21) | (9u << 16) | (14u << 11);
    assert(n64_bus_write32(&machine, 0x100u, mfc0_t0_prid));
    assert(n64_bus_write32(&machine, 0x104u, dmfc0_t1_epc));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.cp0[15] = 0x80000001u;
    cpu.cp0[14] = 0x1234567887654321ull;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[8] == 0xffffffff80000001ull);
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0x1234567887654321ull);

    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.cp0[9] = 0u;
    cpu.cp0[11] = 1u;
    cpu.cp0[12] = 0x8001u;
    assert(n64_bus_write32(&machine, 0x100u, 0u));
    assert(n64_bus_write32(&machine, 0x104u, 0u));
    assert(n64_cpu_step(&cpu, &machine));
    assert(!n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[13] & (1ull << 15));
    assert(((cpu.cp0[13] >> 2) & 0x1fu) == 0u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_fpu_divide_by_zero_exception(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    uint32_t div_s_f3_f1_f2 =
        (0x11u << 26) | (16u << 21) | (2u << 16) |
        (1u << 11) | (3u << 6) | 0x03u;
    assert(n64_bus_write32(&machine, 0x100u, div_s_f3_f1_f2));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.fpr[1] = 0x3f800000u; /* 1.0f */
    cpu.fpr[2] = 0u;          /* 0.0f */
    cpu.fcr31 = 1u << 10;     /* Enable divide-by-zero trap. */

    assert(!n64_cpu_step(&cpu, &machine));
    assert(((cpu.cp0[13] >> 2) & 0x1fu) == 15u); /* ExcCode FPE */
    assert(cpu.cp0[14] == 0xffffffff80000100ull);
    assert(cpu.fcr31 & (1u << 15)); /* FCSR Cause: divide by zero */
    assert(cpu.fpu_exception_pending);
    assert(cpu.fpr[3] == 0u); /* Trapping operation did not commit its result. */

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_cop1_arithmetic(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t program[] = {
        enc_i(0x0f, 0, 8, 0x3fc0),
        (0x11u << 26) | (4u << 21) | (8u << 16) | (1u << 11),
        enc_i(0x0f, 0, 8, 0x4010),
        (0x11u << 26) | (4u << 21) | (8u << 16) | (2u << 11),
        (0x11u << 26) | (16u << 21) | (2u << 16) | (1u << 11) | (3u << 6),
        (0x11u << 26) | (16u << 21) | (2u << 16) | (1u << 11) | 0x34u,
        (0x11u << 26) | (9u << 16) | (3u << 11),
        (0x11u << 26) | (16u << 21) | (1u << 11) | (4u << 6) | 0x24u,
        (0x11u << 26) | (10u << 16) | (4u << 11)
    };
    for (unsigned i = 0; i < sizeof(program) / sizeof(program[0]); i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    n64_cpu_run(&cpu, &machine, (uint32_t)(sizeof(program) / sizeof(program[0])));
    assert((uint32_t)cpu.gpr[9] == 0x40700000u);
    assert((uint32_t)cpu.gpr[10] == 2u);
    assert(cpu.fcr31 & (1u << 23));

    /* Exercise all four FCR31 rounding modes for positive and negative
     * single/double results one quarter-ULP beyond the nearest midpoint. */
    const uint32_t add_round_s = (0x11u << 26) | (16u << 21) |
                                 (4u << 16) | (2u << 11) | (10u << 6);
    const uint32_t add_round_d = (0x11u << 26) | (17u << 21) |
                                 (8u << 16) | (6u << 11) | (12u << 6);
    assert(n64_bus_write32(&machine, 0x200u, add_round_s));
    assert(n64_bus_write32(&machine, 0x204u, add_round_d));
    const uint32_t expected_pos_s[4] = {
        0x3f800001u, 0x3f800000u, 0x3f800001u, 0x3f800000u
    };
    const uint32_t expected_neg_s[4] = {
        0xbf800001u, 0xbf800000u, 0xbf800000u, 0xbf800001u
    };
    const uint64_t expected_pos_d[4] = {
        0x3ff0000000000001ull, 0x3ff0000000000000ull,
        0x3ff0000000000001ull, 0x3ff0000000000000ull
    };
    const uint64_t expected_neg_d[4] = {
        0xbff0000000000001ull, 0xbff0000000000000ull,
        0xbff0000000000000ull, 0xbff0000000000001ull
    };
    for (unsigned mode = 0; mode < 4; mode++) {
        n64_cpu_reset(&cpu);
        cpu.cp0[12] |= (1ull << 29); /* Enable COP1 after reset. */
        cpu.fpr[2] = 0x3f800000u;
        cpu.fpr[4] = 0x33c00000u;
        cpu.fpr[6] = 0x3ff0000000000000ull;
        cpu.fpr[8] = 0x3ca8000000000000ull;
        cpu.fcr31 = mode;
        cpu.pc = 0xffffffff80000200ull;
        cpu.next_pc = cpu.pc + 4u;
        n64_cpu_run(&cpu, &machine, 2u);
        assert((uint32_t)cpu.fpr[10] == expected_pos_s[mode]);
        assert(cpu.fpr[12] == expected_pos_d[mode]);

        n64_cpu_reset(&cpu);
        cpu.cp0[12] |= (1ull << 29); /* Enable COP1 after reset. */
        cpu.fpr[2] = 0xbf800000u;
        cpu.fpr[4] = 0xb3c00000u;
        cpu.fpr[6] = 0xbff0000000000000ull;
        cpu.fpr[8] = 0xbca8000000000000ull;
        cpu.fcr31 = mode;
        cpu.pc = 0xffffffff80000200ull;
        cpu.next_pc = cpu.pc + 4u;
        n64_cpu_run(&cpu, &machine, 2u);
        assert((uint32_t)cpu.fpr[10] == expected_neg_s[mode]);
        assert(cpu.fpr[12] == expected_neg_d[mode]);
    }

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_64bit_trap_instructions(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write32(&machine, 0x100u, (8u << 21) | (9u << 16) | 0x30u)); /* TGE */
    assert(n64_bus_write32(&machine, 0x104u, enc_i(0x01, 8, 8, 1))); /* TGEI */
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0x0000000080000000ull;
    cpu.gpr[9] = 1u;
    assert(!n64_cpu_step(&cpu, &machine));
    assert(((cpu.cp0[13] >> 2) & 0x1fu) == 13u);

    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000104ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 1u;
    assert(!n64_cpu_step(&cpu, &machine));
    assert(((cpu.cp0[13] >> 2) & 0x1fu) == 13u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_unaligned_64bit_memory_ops(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write64(&machine, 0x300u, 0x0102030405060708ull));
    const uint32_t program[] = {
        enc_i(0x1a, 8, 9, 0), /* LDL */
        enc_i(0x1b, 8, 9, 0), /* LDR */
        enc_i(0x2c, 8, 9, 0), /* SDL */
        enc_i(0x2d, 8, 9, 0)  /* SDR */
    };
    for (unsigned i = 0; i < 4; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0xffffffff80000301ull;
    cpu.gpr[9] = 0xaabbccddeeff0011ull;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0x0203040506070811ull);

    cpu.gpr[8] = 0xffffffff80000305ull;
    cpu.gpr[9] = 0xaabbccddeeff0011ull;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0xaabb010203040506ull);

    assert(n64_bus_write64(&machine, 0x300u, 0xaabbccddeeff0011ull));
    cpu.gpr[8] = 0xffffffff80000301ull;
    cpu.gpr[9] = 0x1122334455667788ull;
    assert(n64_cpu_step(&cpu, &machine));
    uint64_t value = 0;
    assert(n64_bus_read64(&machine, 0x300u, &value));
    assert(value == 0xaa11223344556677ull);

    assert(n64_bus_write64(&machine, 0x300u, 0xaabbccddeeff0011ull));
    cpu.gpr[8] = 0xffffffff80000305ull;
    cpu.gpr[9] = 0x1122334455667788ull;
    assert(n64_cpu_step(&cpu, &machine));
    assert(n64_bus_read64(&machine, 0x300u, &value));
    assert(value == 0x3344556677880011ull);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_divide_by_zero_results(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;

    const uint32_t div = (8u << 21) | (9u << 16) | 0x1au;
    const uint32_t divu = (8u << 21) | (9u << 16) | 0x1bu;
    const uint32_t ddiv = (8u << 21) | (9u << 16) | 0x1eu;
    const uint32_t ddivu = (8u << 21) | (9u << 16) | 0x1fu;
    assert(n64_bus_write32(&machine, 0x100u, div));
    assert(n64_bus_write32(&machine, 0x104u, divu));
    assert(n64_bus_write32(&machine, 0x108u, ddiv));
    assert(n64_bus_write32(&machine, 0x10cu, ddivu));

    cpu.gpr[8] = (uint64_t)(int64_t)-7;
    cpu.gpr[9] = 0;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.lo == 1u && cpu.hi == (uint64_t)(int64_t)-7);

    cpu.pc = 0xffffffff80000104ull; cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 7u; cpu.gpr[9] = 0;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.lo == 0xffffffffull && cpu.hi == 7u);

    cpu.pc = 0xffffffff80000108ull; cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = UINT64_C(0x8000000000000001); cpu.gpr[9] = 0;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.lo == 1u && cpu.hi == UINT64_C(0x8000000000000001));

    cpu.pc = 0xffffffff8000010cull; cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = UINT64_C(0x123456789abcdef0); cpu.gpr[9] = 0;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.lo == UINT64_MAX && cpu.hi == UINT64_C(0x123456789abcdef0));

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_cache_instruction_translates_address(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0x00400000u;
    uint32_t cache = (0x2fu << 26) | (8u << 21) | (0u << 16);
    uint32_t pref = (0x33u << 26) | (8u << 21);
    assert(n64_bus_write32(&machine, 0x100u, cache));
    assert(n64_bus_write32(&machine, 0x104u, pref));
    uint64_t cycles_before_fault = machine.cycles;
    assert(!n64_cpu_step(&cpu, &machine));
    assert(machine.cycles == cycles_before_fault + 1u);
    assert(((cpu.cp0[13] >> 2) & 31u) == 2u); /* TLB load exception. */
    assert(cpu.cp0[8] == 0x00400000u);

    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000104ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0x00400000u;
    assert(n64_cpu_step(&cpu, &machine)); /* PREF must not fault on a TLB miss. */

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_ext_ins_bitfield_operations(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;

    uint32_t ext = (0x1fu << 26) | (8u << 21) | (9u << 16) |
                   (7u << 11) | (8u << 6) | 0x00u; /* EXT t1,t0,8,8 */
    uint32_t ins = (0x1fu << 26) | (8u << 21) | (9u << 16) |
                   (15u << 11) | (8u << 6) | 0x04u; /* INS t1,t0,8,8 */
    assert(n64_bus_write32(&machine, 0x100u, ext));
    assert(n64_bus_write32(&machine, 0x104u, ins));

    cpu.gpr[8] = 0x12345678u;
    cpu.gpr[9] = 0xffffffffaabbccddu;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0x56u);

    cpu.pc = 0xffffffff80000104ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0x000000abu;
    cpu.gpr[9] = 0xffffffffaabbccddu;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.gpr[9] == 0xffffffffaabbabddull);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_config_register_writable_cache_mode_only(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = UINT32_MAX;
    uint32_t mtc0_config = (0x10u << 26) | (4u << 21) |
                           (8u << 16) | (16u << 11);
    assert(n64_bus_write32(&machine, 0x100u, mtc0_config));
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[16] == 0x0006e467u);

    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0u;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[16] == 0x0006e460u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_count_compare_divider(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.cp0[11] = 2u; /* Compare */
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[9] == 0u); /* Count advances once per two CPU cycles. */
    assert(!(cpu.cp0[13] & (1ull << 15)));
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[9] == 1u);
    assert(!(cpu.cp0[13] & (1ull << 15)));
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[9] == 1u);
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[9] == 2u);
    assert(cpu.cp0[13] & (1ull << 15));

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_64bit_branch_comparisons(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t program[] = {
        enc_i(0x04, 8, 9, 2),       /* BEQ must compare the full 64-bit GPRs. */
        enc_i(0x09, 0, 10, 1),      /* delay slot */
        enc_i(0x09, 0, 11, 2),      /* fall-through */
        enc_i(0x09, 0, 12, 3)       /* taken target */
    };
    for (unsigned i = 0; i < 4; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0x00000000ffffffffull;
    cpu.gpr[9] = 0xffffffffffffffffull;
    n64_cpu_run(&cpu, &machine, 3u);
    assert(cpu.gpr[10] == 1u);
    assert(cpu.gpr[11] == 2u);
    assert(cpu.gpr[12] == 0u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_delay_slot_exception(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t program[] = { enc_i(0x04, 0, 0, 2), 0x0000000cu, 0u, 0u };
    for (unsigned i = 0; i < 4; i++)
        assert(n64_bus_write32(&machine, 0x100u + i * 4u, program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc = 0xffffffff80000100ull;
    cpu.next_pc = cpu.pc + 4u;
    assert(n64_cpu_step(&cpu, &machine));
    assert(cpu.delay_slot);
    assert(cpu.branch_pc == 0xffffffff80000100ull);
    assert(!n64_cpu_step(&cpu, &machine));
    assert(cpu.cp0[13] & 0x80000000ull);
    assert((cpu.cp0[13] & 0x7cu) == (8u << 2));
    assert(cpu.cp0[14] == 0xffffffff80000100ull);
    assert(cpu.pc == 0xffffffff80000180ull);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_kernel_segments_obey_privilege_mode(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    assert(n64_bus_write32(&machine, 0x200u, 0xdecafbadU));

    const uint32_t program[] = {
        enc_i(0x23, 8, 10, 0) /* lw t2, 0(t0) */
    };
    assert(n64_bus_write32(&machine, 0x100u, program[0]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.tlb[0].entry_hi = 0x00400000u;
    cpu.tlb[0].entry_lo0 = 0x07u; /* PFN 0, global, valid, dirty. */
    cpu.tlb[0].entry_lo1 = 0x07u;
    cpu.pc = 0x00400100u;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0xffffffff80000200ull;
    cpu.cp0[12] = 2u << 3; /* User mode. */
    n64_cpu_run(&cpu, &machine, 1u);
    assert(((cpu.cp0[13] >> 2) & 31u) == 4u); /* Address error on KSEG0 access. */
    assert(cpu.cp0[8] == 0xffffffff80000200ull);

    n64_cpu_reset(&cpu);
    cpu.tlb[0].entry_hi = 0x00400000u;
    cpu.tlb[0].entry_lo0 = 0x07u;
    cpu.tlb[0].entry_lo1 = 0x07u;
    cpu.pc = 0x00400100u;
    cpu.next_pc = cpu.pc + 4u;
    cpu.gpr[8] = 0xffffffff80000200ull;
    cpu.cp0[12] = (2u << 3) | 2u; /* EXL forces kernel privilege. */
    n64_cpu_run(&cpu, &machine, 1u);
    assert(cpu.gpr[10] == 0xdecafbadU);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_tlb_translation(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* Map virtual 0x00400000..0x00400fff to physical RDRAM page 0x1000. */
    assert(n64_bus_write32(&machine, 0x1000u, 0xdecafbadU));
    const uint32_t program[] = {
        enc_i(0x0f,0,8,0x0040), /* lui t0, 0x0040 */
        enc_i(0x0d,0,9,0x0047), /* ori t1, zero, PFN 1 + G/V/D */
        (0x10u<<26)|(4u<<21)|(9u<<16)|(2u<<11),  /* mtc0 t1, EntryLo0 */
        (0x10u<<26)|(4u<<21)|(9u<<16)|(3u<<11),  /* mtc0 t1, EntryLo1 */
        (0x10u<<26)|(4u<<21)|(8u<<16)|(10u<<11), /* mtc0 t0, EntryHi */
        0x42000002u, /* tlbwi */
        enc_i(0x23,8,10,0) /* lw t2, 0(t0) */
    };
    for (unsigned i=0;i<sizeof(program)/sizeof(program[0]);i++)
        assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull;
    cpu.next_pc=cpu.pc+4;
    n64_cpu_run(&cpu,&machine,7);
    assert(cpu.gpr[8]==0x00400000u);
    assert(cpu.gpr[10]==0xffffffffdecafbadull);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vr4300_unaligned_word_access(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    assert(n64_bus_write32(&machine,0x300u,0x11223344u));
    assert(n64_bus_write32(&machine,0x304u,0x55667788u));

    const uint32_t program[] = {
        enc_i(0x0f,0,9,0xaabb),      /* t1 = 0xaabb0000 */
        enc_i(0x0d,9,9,0xccdd),      /* t1 = 0xaabbccdd */
        enc_i(0x22,8,9,1),           /* lwl t1, 1(t0) */
        enc_i(0x26,8,9,4),           /* lwr t1, 4(t0) */
        enc_i(0x2a,10,9,1),          /* swl t1, 1(t2) */
        enc_i(0x2e,10,9,4)           /* swr t1, 4(t2) */
    };
    for(unsigned i=0;i<sizeof(program)/sizeof(program[0]);i++)
        assert(n64_bus_write32(&machine,0x100u+i*4u,program[i]));

    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.pc=0xffffffff80000100ull;
    cpu.next_pc=cpu.pc+4;
    cpu.gpr[8]=0xffffffff80000300ull;
    cpu.gpr[10]=0xffffffff80000400ull;
    n64_cpu_run(&cpu,&machine,6);
    assert(cpu.gpr[9]==0x22334455u);
    assert(cpu.instructions == 6u);
    uint32_t word=0;
    assert(n64_bus_read32(&machine,0x400u,&word) && word==0x00223344u);
    assert(n64_bus_read32(&machine,0x404u,&word) && word==0x55000000u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_ri_registers(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write32(&machine,0x04700000u,0x12345678u)); /* RI_MODE */
    assert(n64_bus_write32(&machine,0x04700008u,0x00000001u)); /* current load */
    assert(n64_bus_write32(&machine,0x0470000cu,0x00000014u)); /* select */
    uint32_t value=0;
    assert(n64_bus_read32(&machine,0x04700000u,&value) && value==0x12345678u);
    assert(n64_bus_read32(&machine,0x04700008u,&value) && value==0x1eu);
    assert(machine.ri_current_loaded && machine.ri_regs[3]==0x14u);
    assert(n64_bus_write32(&machine,0x0470001cu,0u)); /* bank status */
    assert(n64_bus_read32(&machine,0x0470001cu,&value) && value==0x00ffu);
    assert(n64_bus_write32(&machine,0x04700018u,0xffffffffu)); /* clear error */
    assert(n64_bus_read32(&machine,0x04700018u,&value) && value==0u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}




static void test_rdp_partial_command_retention(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* An unshaded triangle is four 64-bit words; first submit only its header. */
    machine.rdram[0] = 0x08u;
    assert(n64_bus_write32(&machine, 0x04100000u, 0u));
    assert(n64_bus_write32(&machine, 0x04100004u, 8u));
    assert(machine.rdp_commands_processed == 0u);
    assert(machine.rdp_queue_size == 1u);
    assert(machine.dpc_ready);

    /* The next END extends the stream; the saved header completes with 3 words. */
    assert(n64_bus_write32(&machine, 0x04100004u, 32u));
    assert(machine.rdp_commands_processed == 1u);
    assert(machine.rdp_queue_size == 0u);
    assert(machine.rdp_queue_offset == 0u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}



static void test_ai_dma_duration_and_completion(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    machine.ai_regs[4] = 1521u;
    assert(n64_bus_write32(&machine, 0x04500000u, 0u));
    assert(n64_bus_write32(&machine, 0x04500004u, 0x4000u));
    assert(machine.ai_dma_count == 1u);
    assert(machine.ai_dma[0].samples_total == 4096u);
    assert(machine.ai_dma[0].cycles_remaining == 12005470u);

    n64_machine_advance_cycles(&machine, 12005470u);
    assert(machine.ai_dma_count == 0u);
    assert(machine.ai_regs[1] == 0u);
    assert(machine.mi_intr & N64_MI_INTR_AI);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vi_scanline_register_history(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    const uint32_t initial_hstart = 0x00100200u;
    const uint32_t initial_xscale = 0x00000400u;
    const uint32_t next_hstart = 0x00200300u;
    const uint32_t next_xscale = 0x00000600u;
    assert(n64_bus_write32(&machine, 0x04400024u, initial_hstart));
    assert(n64_bus_write32(&machine, 0x04400030u, initial_xscale));
    n64_machine_advance_cycles(&machine, machine.vi_cycles_per_line);
    assert(machine.vi_scanline_hstart[2] == initial_hstart);
    assert(machine.vi_scanline_xscale[2] == initial_xscale);

    /* Raster writes become active in the history at the next line boundary. */
    assert(n64_bus_write32(&machine, 0x04400024u, next_hstart));
    assert(n64_bus_write32(&machine, 0x04400030u, next_xscale));
    n64_machine_advance_cycles(&machine, machine.vi_cycles_per_line);
    assert(machine.vi_scanline_hstart[4] == next_hstart);
    assert(machine.vi_scanline_xscale[4] == next_xscale);
    assert(machine.vi_scanline_hstart[5] == next_hstart);
    assert(machine.vi_scanline_xscale[5] == next_xscale);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_vi_line_counter_and_interrupt(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    machine.vi_regs[0] = 0x40u; /* Interlaced field timing. */
    machine.vi_regs[3] = 1u;      /* Interrupt on the first half-line of field 1. */
    machine.vi_regs[6] = 2u;      /* Small terminal half-line count for this test. */
    n64_machine_advance_cycles(&machine, 5960u);
    assert(machine.vi_regs[4] == 2u); /* line 1, field 0 */
    n64_machine_advance_cycles(&machine, 5960u);
    assert(machine.vi_regs[4] == 1u); /* line 0, field 1 */
    assert(machine.mi_intr & N64_MI_INTR_VI);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_rdp_sync_full_command(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* A one-word SyncFull command must complete and raise MI DP. */
    machine.rdp_backend = (void *)(uintptr_t)1u;
    test_rdp_reset_counters();
    machine.rdram[0] = 0x29u;
    machine.rdram[1] = 0;
    machine.rdram[2] = 0;
    machine.rdram[3] = 0;
    assert(n64_bus_write32(&machine, 0x04100000u, 0u));
    assert(n64_bus_write32(&machine, 0x04100004u, 8u));
    assert(machine.mi_intr & N64_MI_INTR_DP);
    assert(machine.rdp_commands_processed == 1u);
    assert(test_rdp_sync_calls == 1u);
    assert(test_rdp_enqueue_calls == 1u);
    uint32_t current = 0;
    assert(n64_bus_read32(&machine, 0x04100008u, &current));
    assert(current == 8u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_rsp_shared_machine_clock(void)
{
    N64Machine machine = {0};
    RomImage rom = {0};
    uint8_t rom_data[0x2000] = {0};
    rom.data = rom_data;
    rom.size = sizeof(rom_data);
    assert(n64_machine_init(&machine, &rom));
    n64_rsp_reset();

    /* A minimal RSP task: BREAK at the initial PC. Starting the SP through
     * SP_STATUS schedules it; advancing the machine clock executes it. */
    machine.sp_mem[0] = 0x0000000du;
    machine.sp_regs[4] = 1u;
    assert(n64_bus_write32(&machine, 0x04040010u, 1u));
    assert(machine.sp_task_pending);
    n64_machine_advance_cycles(&machine, 3u);
    assert(!machine.sp_task_pending);
    assert(machine.sp_regs[4] & 1u);
    assert(machine.sp_regs[4] & 2u);
    n64_rsp_reset();
    n64_machine_destroy(&machine);
}

static void test_sp_task_control_registers(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    uint32_t value = 0;
    assert(n64_bus_write32(&machine, 0x04000000u, 0x12345678u));
    uint8_t byte = 0;
    assert(n64_bus_read8(&machine, 0x04000000u, &byte) && byte == 0x12u);
    assert(n64_bus_read8(&machine, 0x04000001u, &byte) && byte == 0x34u);
    assert(n64_bus_read8(&machine, 0x04000002u, &byte) && byte == 0x56u);
    assert(n64_bus_read8(&machine, 0x04000003u, &byte) && byte == 0x78u);
    assert(n64_bus_write8(&machine, 0x04000001u, 0xabu));
    assert(n64_bus_read32(&machine, 0x04000000u, &value) && value == 0x12ab5678u);

    assert(n64_bus_write32(&machine, 0x04080000u, 0x123u));
    assert(n64_bus_read32(&machine, 0x04080000u, &value));
    assert(value == 0x120u); /* SP_PC is word-aligned within 4 KiB IMEM. */
    assert(!machine.sp_task_pending);
    assert(n64_bus_write32(&machine, 0x04040010u, 2u)); /* set HALT */

    assert(n64_bus_write32(&machine, 0x04040010u, 1u)); /* clear HALT */
    assert(machine.sp_task_pending);
    assert(n64_bus_read32(&machine, 0x04040010u, &value));
    assert((value & 1u) == 0u);

    /* SP semaphore reads return the old value and set it; any write clears it. */
    assert(n64_bus_read32(&machine, N64_SP_REG_BASE + 0x1cu, &value) && value == 0u);
    assert(machine.sp_regs[7] == 1u);
    assert(n64_bus_read32(&machine, N64_SP_REG_BASE + 0x1cu, &value) && value == 1u);
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x1cu, 0xffffffffu));
    assert(machine.sp_regs[7] == 0u);
    assert(n64_bus_read32(&machine, N64_SP_REG_BASE + 0x1cu, &value) && value == 0u);
    assert(machine.sp_regs[7] == 1u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}


static void test_rsp_dma_full_stall_retries_rd_len(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /* A 32-byte and a 16-byte transfer occupy both SP DMA queue entries. */
    for (unsigned i = 0; i < 0x30u; i += 4u)
        assert(n64_bus_write32(&machine, 0x100u + i, 0x11110000u + i));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE, 0x0000u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 4u, 0x0100u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 8u, 31u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE, 0x0010u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 4u, 0x0140u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 8u, 15u));
    assert(machine.sp_dma_count == 2u);

    /*
     * ADDIU r8, r0, 15; MTC0 r8, RD_LEN; BREAK. The MTC0 remains at PC 4
     * while DMA_FULL is asserted. Once the first descriptor completes, the
     * same instruction is retried and the third descriptor enters the FIFO.
     */
    machine.sp_mem[0x1000u / 4u] = (0x09u << 26) | (8u << 16) | 15u;
    machine.sp_mem[0x1004u / 4u] = (0x10u << 26) | (4u << 21) |
                                   (8u << 16) | (2u << 11);
    machine.sp_mem[0x1008u / 4u] = 0x0000000du;
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE, 0x0020u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 4u, 0x0160u));
    assert(n64_bus_write32(&machine, 0x04080000u, 0u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x10u, 1u));

    n64_machine_advance_cycles(&machine, 4u);
    assert(machine.sp_dma_count == 2u);
    assert(machine.sp_pc == 4u);
    assert((machine.sp_regs[4] & 0x08u) != 0u);

    n64_machine_advance_cycles(&machine, 6u);
    assert(machine.sp_dma_count == 2u);
    assert(machine.sp_dma_queue[machine.sp_dma_head].sp_address == 0x0010u);
    assert(machine.sp_regs[4] & 0x02u); /* RSP BREAK retired normally. */

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_rsp_observes_completed_imem_dma_beat(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    /*
     * Upload an RSP BREAK instruction to IMEM and release the initially
     * halted SP. The first RSP instruction slot coincides with the final
     * DMA beat; that beat must become visible before the RSP fetches PC 0.
     */
    assert(n64_bus_write32(&machine, 0x100u, 0x0000000du));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE, 0x1000u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 4u, 0x100u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 8u, 7u));
    assert(machine.sp_dma_count == 1u);
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x10u, 1u));
    n64_machine_advance_cycles(&machine, 2u);

    assert(machine.sp_dma_count == 0u);
    assert(machine.sp_mem[0x1000u / 4u] == 0x0000000du);
    assert((machine.sp_regs[4] & 0x03u) == 0x03u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_sp_dma_invalidates_ll_reservation(void)
{
    uint8_t rom_bytes[0x1004] = {0x80, 0x37, 0x12, 0x40};
    char rom_path[64];
    write_temp_rom(rom_bytes, sizeof(rom_bytes), rom_path);
    RomImage rom = {0};
    assert(rom_load(&rom, rom_path));

    N64Machine machine;
    assert(n64_machine_init(&machine, &rom));

    /* Seed SP DMEM, then DMA it into RDRAM through the shared MMIO path. */
    assert(n64_bus_write32(&machine, 0x04000000u, 0xaabbccddu));
    assert(n64_bus_write32(&machine, 0x04000004u, 0x11223344u));
    const uint32_t dram_address = 0x00012340u;
    const size_t version_index = dram_address / N64_RDRAM_RESERVATION_GRANULE;
    const uint32_t old_version = machine.rdram_write_versions[version_index];

    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x00u, 0u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x04u, dram_address));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x0cu, 7u));

    uint32_t value = 0;
    assert(n64_bus_read32(&machine, dram_address, &value) && value == 0xaabbccddu);
    assert(n64_bus_read32(&machine, dram_address + 4u, &value) && value == 0x11223344u);
    assert(machine.rdram_write_versions[version_index] != old_version);

    /* An LL reservation made before the DMA must fail its subsequent SC. */
    N64Cpu cpu;
    n64_cpu_reset(&cpu);
    cpu.llbit = true;
    cpu.ll_address = dram_address;
    cpu.ll_version = old_version;
    cpu.gpr[8] = 0xffffffff80000000ull | dram_address;
    cpu.gpr[9] = 0xdeadbeefu;
    const uint32_t sc = (0x38u << 26) | (8u << 21) | (9u << 16);
    assert(n64_bus_write32(&machine, 0x200u, sc));
    cpu.pc = 0xffffffff80000200ull;
    cpu.next_pc = cpu.pc + 4u;
    n64_cpu_run(&cpu, &machine, 1u);
    assert(cpu.gpr[9] == 0u);
    assert(n64_bus_read32(&machine, dram_address, &value) && value == 0xaabbccddu);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
}

static void test_sp_dma_wraps_local_memory_bank(void)
{
    uint8_t rom_bytes[0x1004] = {0x80, 0x37, 0x12, 0x40};
    char rom_path[64];
    write_temp_rom(rom_bytes, sizeof(rom_bytes), rom_path);
    RomImage rom = {0};
    assert(rom_load(&rom, rom_path));

    N64Machine machine;
    assert(n64_machine_init(&machine, &rom));

    const uint32_t source_words[4] = {
        0x01020304u, 0x05060708u, 0x090a0b0cu, 0x0d0e0f10u
    };
    assert(n64_bus_write32(&machine, 0x04000ff8u, source_words[0]));
    assert(n64_bus_write32(&machine, 0x04000ffcu, source_words[1]));
    assert(n64_bus_write32(&machine, 0x04000000u, source_words[2]));
    assert(n64_bus_write32(&machine, 0x04000004u, source_words[3]));

    /* Four 32-bit words cross DMEM's 0xfff -> 0x000 wrap. */
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x00u, 0x0ff8u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x04u, 0x00002000u));
    assert(n64_bus_write32(&machine, N64_SP_REG_BASE + 0x0cu, 15u));

    for (unsigned i = 0; i < 4u; i++) {
        uint32_t actual = 0;
        assert(n64_bus_read32(&machine, 0x2000u + i * 4u, &actual));
        assert(actual == source_words[i]);
    }

    n64_machine_destroy(&machine);
    rom_unload(&rom);
}

static void test_rdram_register_interface(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    assert(n64_bus_write32(&machine,0x04700008u,1u)); /* RI_CURRENT_LOAD */
    assert(n64_bus_write32(&machine,0x0470000cu,0x14u)); /* select RDRAM */
    assert(n64_bus_write32(&machine,0x03f8000cu,1u<<25)); /* broadcast RDRAM enable */
    uint32_t value=0;
    assert(n64_bus_read32(&machine,0x03f00000u,&value) && value==0xb4190010u);
    assert(n64_bus_read32(&machine,0x03f00024u,&value) && value==0x00000500u);
    assert(n64_bus_write32(&machine,0x03f80200u,0x12345678u)); /* broadcast row */
    assert(n64_bus_read32(&machine,0x03f00200u,&value) && value==0x12345678u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_hle_boot_and_cic_detection(void)
{
    uint8_t bytes[0x3000]={0x80,0x37,0x12,0x40};
    bytes[8]=0x80; bytes[9]=0x00; bytes[10]=0x04; bytes[11]=0x00;
    bytes[0x1000]=0x24; bytes[0x1001]=0x08; bytes[0x1002]=0x00; bytes[0x1003]=0x01;
    char path[64];
    write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0};
    assert(rom_load(&rom,path));
    N64Machine machine={0};
    assert(n64_machine_init(&machine,&rom));
    assert(machine.cic_model==N64_CIC_UNKNOWN);
    assert(machine.cic_seed==0x3fu);
    N64Cpu cpu;
    assert(n64_cpu_boot_hle(&cpu,&machine));
    assert(cpu.pc==0xffffffff80000400ull);
    assert(cpu.gpr[4]==0 && cpu.gpr[5]==1);
    assert(cpu.gpr[6]==0xffffffffa4001f0cull);
    assert(cpu.gpr[29]==0xffffffffa4001ff0ull);
    assert(machine.pif_boot_state==N64_PIF_BOOT_HLE_READY);
    assert(machine.pif_rom_lockout && machine.pif_reset_enabled);
    assert(machine.pif_ram[0x26u]==machine.cic_seed);
    assert(machine.pif_ram[0x27u]==machine.cic_seed);
    uint32_t word=0;
    assert(n64_bus_read32(&machine,0x80000400u,&word) && word==0x24080001u);
    assert(n64_bus_read32(&machine,0x80000318u,&word) && word==N64_RDRAM_BASE_SIZE);
    /* HLE bypasses IPL3, but must leave the RDRAM interface in the state
     * expected by software running after the boot handoff. */
    assert(machine.ri_current_loaded && machine.ri_regs[3] == 0x14u);
    assert(n64_bus_write32(&machine,0x03f8000cu,1u<<25));
    assert(n64_bus_read32(&machine,0x03f00000u,&word) && word==0xb4190010u);
    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_cic_6105_pif_challenge(void)
{
    uint8_t bytes[0x1000]={0x80,0x37,0x12,0x40};
    char path[64];
    write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0};
    assert(rom_load(&rom,path));
    N64Machine machine={0};
    assert(n64_machine_init(&machine,&rom));
    machine.cic_model=N64_CIC_6105;
    for(unsigned i=0;i<15;i++) machine.pif_ram[0x30u+i]=(uint8_t)(i*7u+3u);
    machine.pif_ram[63]=0x02u;
    n64_machine_pif_challenge(&machine);
    assert((machine.pif_ram[63]&0x02u)==0);
    assert(machine.pif_ram[0x30]!=0x03u);
    assert(machine.pif_ram[0x3eu]==0u);
    assert(machine.pif_ram[0x2eu]==0u && machine.pif_ram[0x2fu]==0u);
    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_generic_pif_challenge_complements_all_nibbles(void)
{
    uint8_t bytes[0x1000]={0x80,0x37,0x12,0x40};
    char path[64];
    write_temp_rom(bytes,sizeof(bytes),path);
    RomImage rom={0};
    assert(rom_load(&rom,path));
    N64Machine machine={0};
    assert(n64_machine_init(&machine,&rom));
    machine.cic_model=N64_CIC_UNKNOWN;
    uint8_t expected[15];
    for(unsigned i=0;i<15u;i++) {
        machine.pif_ram[0x30u+i]=(uint8_t)(i*7u+3u);
        expected[i]=(uint8_t)~machine.pif_ram[0x30u+i];
    }
    machine.pif_ram[63]=0x02u;
    n64_machine_pif_challenge(&machine);
    for(unsigned i=0;i<15u;i++)
        assert(machine.pif_ram[0x30u+i]==expected[i]);
    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_controller_reset_recenters_analog_axes(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    machine.controller[0].connected = true;
    machine.controller[0].stick_x = 24;
    machine.controller[0].stick_y = -18;

    machine.pif_ram[0] = 1u;
    machine.pif_ram[1] = 3u;
    machine.pif_ram[2] = 0xffu;
    machine.pif_ram[6] = 0xfeu;
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x500u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(machine.controller[0].center_x == 24);
    assert(machine.controller[0].center_y == -18);

    machine.controller[0].stick_x = 40;
    machine.controller[0].stick_y = -30;
    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 1u;
    machine.pif_ram[1] = 4u;
    machine.pif_ram[2] = 0x01u;
    machine.pif_ram[7] = 0xfeu;
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x600u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert((int8_t)machine.pif_ram[5] == 16);
    assert((int8_t)machine.pif_ram[6] == -12);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_rumble_pak_joybus_protocol(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));
    machine.controller[0].connected = true;

    machine.pif_ram[0] = 1u;
    machine.pif_ram[1] = 3u;
    machine.pif_ram[2] = 0x00u;
    machine.pif_ram[6] = 0xfeu;
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x500u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(machine.pif_ram[3] == 0x05u);
    assert(machine.pif_ram[4] == 0x00u);
    assert(machine.pif_ram[5] == 0x01u);

    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 3u;
    machine.pif_ram[1] = 33u;
    machine.pif_ram[2] = 0x02u;
    machine.pif_ram[3] = 0x80u;
    machine.pif_ram[4] = 0x01u;
    machine.pif_ram[38] = 0xfeu;
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x600u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    n64_machine_advance_cycles(&machine, 0x900u);
    for (unsigned i = 0; i < 32u; i++)
        assert(machine.pif_ram[5u + i] == 0x80u);
    assert(machine.pif_ram[37] == 0xb8u);

    memset(machine.pif_ram, 0, sizeof(machine.pif_ram));
    machine.pif_ram[0] = 35u;
    machine.pif_ram[1] = 1u;
    machine.pif_ram[2] = 0x03u;
    machine.pif_ram[3] = 0xc0u;
    machine.pif_ram[4] = 0x1bu;
    machine.pif_ram[5] = 1u;
    machine.pif_ram[38] = 0xfeu;
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x700u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    n64_machine_advance_cycles(&machine, 0x900u);
    assert(machine.controller[0].rumble_active);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

static void test_pif_controller_read(void)
{
    uint8_t bytes[0x80] = {0x80, 0x37, 0x12, 0x40};
    char path[64];
    write_temp_rom(bytes, sizeof(bytes), path);
    RomImage rom = {0};
    assert(rom_load(&rom, path));
    N64Machine machine = {0};
    assert(n64_machine_init(&machine, &rom));

    machine.controller[0].connected = true;
    machine.controller[0].buttons = 0x8123u;
    machine.controller[0].stick_x = -12;
    machine.controller[0].stick_y = 34;
    assert(n64_bus_write32(&machine, 0x500u, 0x01040100u));
    assert(n64_bus_write32(&machine, 0x504u, 0u));
    assert(n64_bus_write32(&machine, 0x53cu, 0x00000001u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x500u));
    assert(n64_bus_write32(&machine, 0x04800010u, 0x1fc007c0u));

    /* SI write parses the command list but does not execute the controller request. */
    assert(machine.joy_address[0] == 0u);
    assert(!machine.joy_skip[0]);
    assert(!machine.joy_reset[0]);
    assert(machine.pif_ram[3] == 0x00u);
    assert(machine.pif_ram[63] == 0u);

    assert(n64_bus_write32(&machine, 0x04800000u, 0x600u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    assert(machine.pif_ram[3] == 0x81u);
    assert(machine.pif_ram[4] == 0x23u);
    assert((int8_t)machine.pif_ram[5] == -12);
    assert((int8_t)machine.pif_ram[6] == 34);

    uint32_t word = 0, word2 = 0;
    assert(n64_bus_read32(&machine, 0x600u, &word));
    assert(n64_bus_read32(&machine, 0x604u, &word2));
    assert(word == 0x01040181u);
    assert(word2 == 0x23f42200u);

    /* The CPU can also submit a command by writing PIF RAM directly. */
    assert(n64_bus_write32(&machine, 0x1fc007c0u, 0x01040100u));
    assert(n64_bus_write32(&machine, 0x1fc007c4u, 0u));
    assert(n64_bus_write32(&machine, 0x1fc007fcu, 1u));
    assert(!machine.joy_skip[0]);
    assert(machine.joy_address[0] == 0u);
    assert(n64_bus_write32(&machine, 0x04800000u, 0x700u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
    assert(n64_bus_read32(&machine, 0x700u, &word));
    assert(n64_bus_read32(&machine, 0x704u, &word2));
    assert(word == 0x01040181u);
    assert(word2 == 0x23f42200u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

int main(void)
{
    test_rom_byte_orders();
    test_machine_bus_and_mi();
    test_rdp_command_lengths_and_large_display_lists();
    test_dpc_start_end_latching();
    test_vi_frame_context_rotation();
    test_rdp_xbus_and_triangle_command_ingestion();
    test_pi_cartridge_dma();
    test_sp_and_si_dma();
    test_vi_and_ai_timing();
    test_vi_pal_and_interlaced_timing();
    test_vr4300_integer_execution();
    test_vr4300_wait_and_interrupt_wakeup();
    test_vr4300_64bit_branch_comparisons();
    test_vr4300_divide_by_zero_results();
    test_vr4300_cache_instruction_translates_address();
    test_vr4300_ext_ins_bitfield_operations();
    test_vr4300_config_register_writable_cache_mode_only();
    test_vr4300_count_compare_divider();
    test_vr4300_unaligned_64bit_memory_ops();
    test_vr4300_64bit_trap_instructions();
    test_vr4300_delay_slot_exception();
    test_vr4300_64bit_arithmetic_and_lld_scd();
    test_vr4300_ll_sc_exact_address_reservation();
    test_vr4300_ll_sc_dma_and_store_invalidation();
    test_vr4300_variable_doubleword_shifts();
    test_vr4300_tlb_refill_and_invalid_vectors();
    test_vr4300_eret_error_level_and_exception_level();
    test_vr4300_cop1_register_transfers();
    test_vr4300_cop1x_fused_arithmetic();
    test_vr4300_cop1_single_precision_arithmetic();
    test_vr4300_cop1_fr0_pairing();
    test_vr4300_cop1_arithmetic();
    test_vr4300_fpu_divide_by_zero_exception();
    test_vr4300_cp0_transfer_and_timer();
    test_vr4300_regimm_delay_slot_and_likely();
    test_vr4300_kernel_segments_obey_privilege_mode();
    test_vr4300_tlb_translation();
    test_vr4300_unaligned_word_access();
    test_ri_registers();
    test_rsp_shared_machine_clock();
    test_sp_task_control_registers();
    test_sp_dma_invalidates_ll_reservation();
    test_rsp_observes_completed_imem_dma_beat();
    test_rsp_dma_full_stall_retries_rd_len();
    test_sp_dma_wraps_local_memory_bank();
    test_rdp_sync_full_command();
    test_vi_line_counter_and_interrupt();
    test_vi_scanline_register_history();
    test_ai_dma_duration_and_completion();
    test_rdp_partial_command_retention();
    test_rdram_register_interface();
    test_hle_boot_and_cic_detection();
    test_cic_6105_pif_challenge();
    test_generic_pif_challenge_complements_all_nibbles();
    test_pif_controller_read();
    test_controller_reset_recenters_analog_axes();
    test_rumble_pak_joybus_protocol();
    puts("Paralelogramo core tests passed.");
    return 0;
}
