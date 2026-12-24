#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *n64_audio_create(void);
void n64_audio_destroy(void *audio);
void n64_audio_poll(void *audio);
void n64_audio_submit_dma(void *audio, const uint8_t *rdram, size_t rdram_size,
                          uint32_t address, uint32_t length,
                          uint32_t dacrate, uint8_t country_code);

#ifdef __cplusplus
}
#endif
