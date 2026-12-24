#include "machine.h"

#include <stdlib.h>
#include <string.h>

#define N64_MI_BASE       0x04300000u
#define N64_MI_MODE       (N64_MI_BASE + 0x00u)
#define N64_MI_VERSION    (N64_MI_BASE + 0x04u)
#define N64_MI_INTR       (N64_MI_BASE + 0x08u)
#define N64_MI_INTR_MASK  (N64_MI_BASE + 0x0cu)
#define N64_MI_VERSION_ID 0x01010101u

static uint32_t physical_address(uint32_t address)
{
    /* KSEG0 and KSEG1 are direct-mapped aliases of physical memory. */
    if (address >= 0x80000000u && address < 0xc0000000u)
        return address & 0x1fffffffu;
    return address;
}

static bool is_mi_register(uint32_t address)
{
    return address >= N64_MI_BASE && address < N64_MI_BASE + 0x10u;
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
    machine->mi_mode = 0x0080u;
    return true;
}

void n64_machine_destroy(N64Machine *machine)
{
    if (!machine)
        return;
    free(machine->rdram);
    memset(machine, 0, sizeof(*machine));
}

void n64_machine_raise_interrupt(N64Machine *machine, N64MiInterrupt interrupt)
{
    if (machine)
        machine->mi_intr |= (uint32_t)interrupt;
}

void n64_machine_clear_interrupt(N64Machine *machine, N64MiInterrupt interrupt)
{
    if (machine)
        machine->mi_intr &= ~(uint32_t)interrupt;
}

bool n64_machine_cpu_interrupt_pending(const N64Machine *machine)
{
    return machine && (machine->mi_intr & machine->mi_intr_mask) != 0;
}

bool n64_bus_read32(const N64Machine *machine, uint32_t address, uint32_t *value)
{
    if (!machine || !value)
        return false;

    uint32_t physical = physical_address(address);
    if (is_mi_register(physical)) {
        switch (physical & 0x0fu) {
        case 0x00: *value = machine->mi_mode; return true;
        case 0x04: *value = N64_MI_VERSION_ID; return true;
        case 0x08: *value = machine->mi_intr; return true;
        case 0x0c: *value = machine->mi_intr_mask; return true;
        default: return false;
        }
    }

    uint8_t b[4];
    for (unsigned i = 0; i < 4; i++) {
        uint32_t byte_address = physical_address(address + i);
        if (byte_address < machine->rdram_size) {
            b[i] = machine->rdram[byte_address];
        } else if (byte_address >= N64_CART_ROM_BASE && machine->rom) {
            size_t offset = (size_t)(byte_address - N64_CART_ROM_BASE);
            if (offset >= machine->rom->size)
                return false;
            b[i] = machine->rom->data[offset];
        } else {
            return false;
        }
    }

    *value = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
             ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    return true;
}

bool n64_bus_read8(const N64Machine *machine, uint32_t address, uint8_t *value)
{
    if (!machine || !value)
        return false;

    uint32_t physical = physical_address(address);
    if (is_mi_register(physical)) {
        uint32_t word;
        if (!n64_bus_read32(machine, physical & ~3u, &word))
            return false;
        unsigned shift = 24u - ((physical & 3u) * 8u);
        *value = (uint8_t)(word >> shift);
        return true;
    }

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

bool n64_bus_read64(const N64Machine *machine, uint32_t address, uint64_t *value)
{
    uint32_t high, low;
    if (!value || !n64_bus_read32(machine, address, &high) ||
        !n64_bus_read32(machine, address + 4, &low))
        return false;
    *value = ((uint64_t)high << 32) | low;
    return true;
}

bool n64_bus_write32(N64Machine *machine, uint32_t address, uint32_t value)
{
    if (!machine)
        return false;

    uint32_t physical = physical_address(address);
    if (is_mi_register(physical)) {
        switch (physical & 0x0fu) {
        case 0x00: {
            uint32_t mode = value & 0x03ffu;
            if (value & 0x0080u)
                mode &= ~0x0100u;
            else if (value & 0x0100u)
                mode |= 0x0100u;

            if (value & 0x0200u)
                mode &= ~0x0080u;
            else if (value & 0x0400u)
                mode |= 0x0080u;

            if (value & 0x0800u)
                machine->mi_intr &= ~(uint32_t)N64_MI_INTR_DP;

            if (value & 0x1000u)
                mode &= ~0x0200u;
            else if (value & 0x2000u)
                mode |= 0x0200u;

            machine->mi_mode = mode;
            return true;
        }
        case 0x0c:
            for (unsigned bit = 0; bit < 6; bit++) {
                uint32_t clear_command = 1u << (bit * 2u);
                uint32_t set_command = 1u << (bit * 2u + 1u);
                if (value & clear_command)
                    machine->mi_intr_mask &= ~(1u << bit);
                else if (value & set_command)
                    machine->mi_intr_mask |= 1u << bit;
            }
            return true;
        default:
            /* MI_VERSION and MI_INTR are read-only from the CPU bus. */
            return false;
        }
    }

    for (unsigned i = 0; i < 4; i++) {
        uint32_t byte_address = physical_address(address + i);
        if (byte_address >= machine->rdram_size)
            return false;
        machine->rdram[byte_address] = (uint8_t)(value >> (24u - i * 8u));
    }
    return true;
}

bool n64_bus_write8(N64Machine *machine, uint32_t address, uint8_t value)
{
    if (!machine)
        return false;

    uint32_t physical = physical_address(address);
    if (is_mi_register(physical)) {
        uint32_t aligned = physical & ~3u;
        uint32_t word;
        if (!n64_bus_read32(machine, aligned, &word))
            return false;
        unsigned shift = 24u - ((physical & 3u) * 8u);
        uint32_t mask = 0xffu << shift;
        word = (word & ~mask) | ((uint32_t)value << shift);
        return n64_bus_write32(machine, aligned, word);
    }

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

bool n64_bus_write64(N64Machine *machine, uint32_t address, uint64_t value)
{
    return n64_bus_write32(machine, address, (uint32_t)(value >> 32)) &&
           n64_bus_write32(machine, address + 4, (uint32_t)value);
}
