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

static void test_machine_bus(void)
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
    uint32_t mi_value = 0;
    assert(n64_bus_read32(&machine, 0x04300000u, &mi_value));
    assert(mi_value == 0x00000080u);
    assert(n64_bus_read32(&machine, 0x04300004u, &mi_value));
    assert(mi_value == 0x01010101u);
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000002u));
    n64_machine_raise_interrupt(&machine, N64_MI_INTR_SP);
    assert(n64_bus_read32(&machine, 0x04300008u, &mi_value));
    assert(mi_value == N64_MI_INTR_SP);
    assert(n64_machine_cpu_interrupt_pending(&machine));
    assert(n64_bus_write32(&machine, 0x0430000cu, 0x00000001u));
    assert(!n64_machine_cpu_interrupt_pending(&machine));
    n64_machine_clear_interrupt(&machine, N64_MI_INTR_SP);

    n64_machine_destroy(&machine);
    rom_unload(&rom);
    unlink(path);
}

int main(void)
{
    test_rom_byte_orders();
    test_machine_bus();
    puts("Paralelogramo core tests passed.");
    return 0;
}
