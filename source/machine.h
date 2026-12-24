#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rom.h"

#define N64_RDRAM_BASE_SIZE (4u * 1024u * 1024u)
#define N64_RDRAM_EXPANDED_SIZE (8u * 1024u * 1024u)
#define N64_CART_ROM_BASE 0x10000000u

typedef struct {
    uint8_t *rdram;
    size_t rdram_size;
    const RomImage *rom;
} N64Machine;

bool n64_machine_init(N64Machine *machine, const RomImage *rom);
void n64_machine_destroy(N64Machine *machine);
bool n64_bus_read8(const N64Machine *machine, uint32_t address, uint8_t *value);
bool n64_bus_read16(const N64Machine *machine, uint32_t address, uint16_t *value);
bool n64_bus_read32(const N64Machine *machine, uint32_t address, uint32_t *value);
bool n64_bus_read64(const N64Machine *machine, uint32_t address, uint64_t *value);
bool n64_bus_write8(N64Machine *machine, uint32_t address, uint8_t value);
bool n64_bus_write16(N64Machine *machine, uint32_t address, uint16_t value);
bool n64_bus_write32(N64Machine *machine, uint32_t address, uint32_t value);
bool n64_bus_write64(N64Machine *machine, uint32_t address, uint64_t value);\nvoid n64_machine_raise_interrupt(N64Machine *machine, N64MiInterrupt interrupt);\nvoid n64_machine_clear_interrupt(N64Machine *machine, N64MiInterrupt interrupt);\nbool n64_machine_cpu_interrupt_pending(const N64Machine *machine);
