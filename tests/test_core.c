#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "machine.h"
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
    assert(n64_bus_read32(&machine, N64_CART_ROM_BASE, &word));
    assert(word == 0x80371240u);
    assert(n64_bus_read32(&machine, 0xb0000000u, &word));
    assert(word == 0x80371240u);
    assert(!n64_bus_write8(&machine, N64_CART_ROM_BASE, 0));
    assert(n64_bus_read32(&machine, 0x04300000u, &word) && word == 0x80u);
    assert(n64_bus_read32(&machine, 0x04300004u, &word) && word == 0x01010101u);
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000002u));
    n64_machine_raise_interrupt(&machine, N64_MI_INTR_SP);
    assert(n64_bus_read32(&machine, 0x04300008u, &word) && word == N64_MI_INTR_SP);
    assert(n64_machine_cpu_interrupt_pending(&machine));
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000001u));
    assert(!n64_machine_cpu_interrupt_pending(&machine));
    n64_machine_clear_interrupt(&machine, N64_MI_INTR_SP);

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

    assert(n64_bus_write32(&machine, 0x04600000u, 0x100u));
    assert(n64_bus_write32(&machine, 0x04600004u, N64_CART_ROM_BASE));
    assert(n64_bus_write32(&machine, 0x04600008u, 15u));
    for (unsigned i = 0; i < 4; i++) {
        uint32_t word = 0;
        assert(n64_bus_read32(&machine, 0x100u + i * 4u, &word));
        assert(word == ((uint32_t)bytes[i * 4] << 24 |
                        (uint32_t)bytes[i * 4 + 1] << 16 |
                        (uint32_t)bytes[i * 4 + 2] << 8 |
                        bytes[i * 4 + 3]));
    }
    assert(machine.mi_intr & N64_MI_INTR_PI);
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
    assert(n64_bus_read32(&machine, 0x04000000u, &word) && word == 0x11223344u);
    assert(n64_bus_read32(&machine, 0x04000004u, &word) && word == 0x55667788u);

    assert(n64_bus_write32(&machine, 0x300u, 0xaabbccddu));
    assert(n64_bus_write32(&machine, 0x304u, 0x01020304u));
    assert(n64_bus_write32(&machine, 0x04800000u, 0x300u));
    assert(n64_bus_write32(&machine, 0x04800010u, 0x1fc007c0u));
    assert(n64_bus_read32(&machine, 0x1fc007c0u, &word) && word == 0xaabbccddu);
    assert(machine.mi_intr & N64_MI_INTR_SI);

    assert(n64_bus_write32(&machine, 0x04800000u, 0x400u));
    assert(n64_bus_write32(&machine, 0x04800004u, 0x1fc007c0u));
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

    assert(n64_bus_write32(&machine, 0x0440000cu, 2u)); /* VI_INTR */
    n64_machine_advance_cycles(&machine, 2u * 2976u);
    assert(machine.mi_intr & N64_MI_INTR_VI);

    n64_machine_clear_interrupt(&machine, N64_MI_INTR_VI);
    assert(n64_bus_write32(&machine, 0x04500010u, 7u)); /* AI_DACRATE */
    assert(n64_bus_write32(&machine, 0x04500000u, 0x1000u));
    assert(n64_bus_write32(&machine, 0x04500004u, 16u)); /* four stereo samples */
    uint32_t status = 0;
    assert(n64_bus_read32(&machine, 0x0450000cu, &status) && (status & 1u));
    n64_machine_advance_cycles(&machine, 31u);
    assert(!(machine.mi_intr & N64_MI_INTR_AI));
    n64_machine_advance_cycles(&machine, 1u);
    assert(machine.mi_intr & N64_MI_INTR_AI);
    assert(n64_bus_read32(&machine, 0x0450000cu, &status) && status == 0u);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

int main(void)
{
    test_rom_byte_orders();
    test_machine_bus_and_mi();
    test_pi_cartridge_dma();
    test_sp_and_si_dma();
    test_vi_and_ai_timing();
    puts("Paralelogramo core tests passed.");
    return 0;
}
