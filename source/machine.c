#include "machine.h"

#include <stdlib.h>
#include <string.h>

static uint32_t physical_address(uint32_t address)
{
    /* KSEG0 and KSEG1 are direct-mapped aliases of physical memory. */
    if ((address >= 0x80000000u && address < 0xc0000000u))
        return address & 0x1fffffffu;
    return address;
}

bool n64_machine_init(N64Machine *machine, const RomImage *rom)
{
    if (!machine || !rom || !rom->data || !rom->size)
        return false;

    memset(machine, 0, sizeof(*machine));
    machine->rdram = calloc(1, N64_RDRAM_BASE_SIZE);
    if (!machine->rdram)
        return false;

    machine->rdram_size = N64_RDRAM_BASE_SIZE;
    machine->rom = rom;
    return true;
}

void n64_machine_destroy(N64Machine *machine)
{
    if (!machine)
        return;
    free(machine->rdram);
    memset(machine, 0, sizeof(*machine));
}

bool n64_bus_read8(const N64Machine *machine, uint32_t address, uint8_t *value)
{
    if (!machine || !value)
        return false;

    uint32_t physical = physical_address(address);
    if (physical < machine->rdram_size) {
        *value = machine->rdram[physical];
        return true;
    }

    if (physical >= N64_CART_ROM_BASE && machine->rom) {
        size_t offset = (size_t)(physical - N64_CART_ROM_BASE);
        if (offset < machine->rom->size) {
            *value = machine->rom->data[offset];
            return true;
        }
    }

    return false;
}

bool n64_bus_read16(const N64Machine *machine, uint32_t address, uint16_t *value)
{
    uint8_t a, b;
    if (!value || !n64_bus_read8(machine, address, &a) ||
        !n64_bus_read8(machine, address + 1, &b))
        return false;
    *value = (uint16_t)(((uint16_t)a << 8) | b);
    return true;
}

bool n64_bus_read32(const N64Machine *machine, uint32_t address, uint32_t *value)
{
    uint8_t b[4];
    if (!value)
        return false;
    for (unsigned i = 0; i < 4; i++)
        if (!n64_bus_read8(machine, address + i, &b[i]))
            return false;
    *value = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
             ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    return true;
}

bool n64_bus_read64(const N64Machine *machine, uint32_t address, uint64_t *value)
{
    uint32_t high, low;
    if (!value || !n64_bus_read32(machine, address, &high) ||
        !n64_bus_read32(machine, address + 4, &low))
        return false;
    *value = ((uint64_t)high << 32) | low;
    return true;
}

bool n64_bus_write8(N64Machine *machine, uint32_t address, uint8_t value)
{
    if (!machine)
        return false;
    uint32_t physical = physical_address(address);
    if (physical >= machine->rdram_size)
        return false;
    machine->rdram[physical] = value;
    return true;
}

bool n64_bus_write16(N64Machine *machine, uint32_t address, uint16_t value)
{
    return n64_bus_write8(machine, address, (uint8_t)(value >> 8)) &&
           n64_bus_write8(machine, address + 1, (uint8_t)value);
}

bool n64_bus_write32(N64Machine *machine, uint32_t address, uint32_t value)
{
    return n64_bus_write8(machine, address, (uint8_t)(value >> 24)) &&
           n64_bus_write8(machine, address + 1, (uint8_t)(value >> 16)) &&
           n64_bus_write8(machine, address + 2, (uint8_t)(value >> 8)) &&
           n64_bus_write8(machine, address + 3, (uint8_t)value);
}

bool n64_bus_write64(N64Machine *machine, uint32_t address, uint64_t value)
{
    return n64_bus_write32(machine, address, (uint32_t)(value >> 32)) &&
           n64_bus_write32(machine, address + 4, (uint32_t)value);
}
