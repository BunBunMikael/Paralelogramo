#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    ROM_BYTE_ORDER_Z64,
    ROM_BYTE_ORDER_V64,
    ROM_BYTE_ORDER_N64
} RomByteOrder;

typedef struct {
    uint8_t *data;
    size_t size;
    char path[1024];
    char title[21];
    uint16_t cartridge_id;
    uint8_t country_code;
    RomByteOrder source_order;
} RomImage;

#ifdef __cplusplus
extern "C" {
#endif

bool rom_load(RomImage *rom, const char *path);
void rom_unload(RomImage *rom);
const char *rom_byte_order_name(RomByteOrder order);

#ifdef __cplusplus
}
#endif
