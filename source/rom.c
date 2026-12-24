#include "rom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N64_ROM_MAX_SIZE (64u * 1024u * 1024u)
#define N64_HEADER_SIZE  0x40u

static void normalize_v64(uint8_t *data, size_t size)
{
    for (size_t i = 0; i + 1 < size; i += 2) {
        uint8_t tmp = data[i];
        data[i] = data[i + 1];
        data[i + 1] = tmp;
    }
}

static void normalize_n64(uint8_t *data, size_t size)
{
    for (size_t i = 0; i + 3 < size; i += 4) {
        uint8_t a = data[i];
        uint8_t b = data[i + 1];
        data[i] = data[i + 3];
        data[i + 1] = data[i + 2];
        data[i + 2] = b;
        data[i + 3] = a;
    }
}

void rom_unload(RomImage *rom)
{
    if (!rom)
        return;
    free(rom->data);
    memset(rom, 0, sizeof(*rom));
}

bool rom_load(RomImage *rom, const char *path)
{
    if (!rom || !path)
        return false;

    rom_unload(rom);

    FILE *file = fopen(path, "rb");
    if (!file)
        return false;

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }

    long file_size = ftell(file);
    if (file_size < (long)N64_HEADER_SIZE ||
        (unsigned long)file_size > N64_ROM_MAX_SIZE ||
        (file_size & 3) != 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }

    uint8_t *data = malloc((size_t)file_size);
    if (!data) {
        fclose(file);
        return false;
    }

    size_t bytes_read = fread(data, 1, (size_t)file_size, file);
    bool read_ok = bytes_read == (size_t)file_size && !ferror(file);
    fclose(file);

    if (!read_ok) {
        free(data);
        return false;
    }

    RomByteOrder order;
    if (data[0] == 0x80 && data[1] == 0x37 &&
        data[2] == 0x12 && data[3] == 0x40) {
        order = ROM_BYTE_ORDER_Z64;
    } else if (data[0] == 0x37 && data[1] == 0x80 &&
               data[2] == 0x40 && data[3] == 0x12) {
        order = ROM_BYTE_ORDER_V64;
        normalize_v64(data, (size_t)file_size);
    } else if (data[0] == 0x40 && data[1] == 0x12 &&
               data[2] == 0x37 && data[3] == 0x80) {
        order = ROM_BYTE_ORDER_N64;
        normalize_n64(data, (size_t)file_size);
    } else {
        free(data);
        return false;
    }

    rom->data = data;
    rom->size = (size_t)file_size;
    rom->source_order = order;
    snprintf(rom->path, sizeof(rom->path), "%s", path);

    memcpy(rom->title, data + 0x20, 20);
    rom->title[20] = '\0';
    for (size_t i = 0; i < 20; i++) {
        if ((unsigned char)rom->title[i] < 0x20 ||
            (unsigned char)rom->title[i] > 0x7e)
            rom->title[i] = ' ';
    }

    rom->cartridge_id = (uint16_t)((data[0x3c] << 8) | data[0x3d]);
    rom->country_code = data[0x3e];
    return true;
}

const char *rom_byte_order_name(RomByteOrder order)
{
    switch (order) {
    case ROM_BYTE_ORDER_Z64: return "z64 / big-endian";
    case ROM_BYTE_ORDER_V64: return "v64 / byte-swapped";
    case ROM_BYTE_ORDER_N64: return "n64 / little-endian";
    default: return "unknown";
    }
}
