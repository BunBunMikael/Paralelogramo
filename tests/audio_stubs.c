#include "../source/audio.h"

void *n64_audio_create(void) { return 0; }
void n64_audio_destroy(void *audio) { (void)audio; }
void n64_audio_poll(void *audio) { (void)audio; }
void n64_audio_submit_dma(void *audio, const uint8_t *rdram, size_t size,
                          uint32_t address, uint32_t length,
                          uint32_t dacrate, uint8_t country)
{
    (void)audio; (void)rdram; (void)size; (void)address;
    (void)length; (void)dacrate; (void)country;
}
