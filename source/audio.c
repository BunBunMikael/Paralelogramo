#include "audio.h"

#include <switch.h>

#include <stdlib.h>
#include <string.h>

#define N64_AUDIO_BUFFER_COUNT 4u
#define N64_AUDIO_BUFFER_SIZE  0x40000u
#define N64_AUDIO_BUFFER_FRAMES (N64_AUDIO_BUFFER_SIZE / 4u)

typedef struct {
    AudioOutBuffer buffers[N64_AUDIO_BUFFER_COUNT];
    bool in_use[N64_AUDIO_BUFFER_COUNT];
    uint32_t output_rate;
    uint32_t resample_source_rate;
    uint64_t resample_phase;
    bool started;
} N64Audio;

static uint32_t n64_audio_clock(uint8_t country)
{
    switch (country) {
    case 'P': case 'D': case 'F': case 'I': case 'S':
    case 'H': case 'L': case 'M': case 'N': case 'R': case 'C':
        return 49656530u;
    case 'B':
        return 48628316u;
    default:
        return 48681812u;
    }
}

void n64_audio_poll(void *opaque)
{
    N64Audio *audio = (N64Audio *)opaque;
    if (!audio || !audio->started)
        return;

    for (;;) {
        AudioOutBuffer *released = NULL;
        u32 count = 0;
        Result rc = audoutGetReleasedAudioOutBuffer(&released, &count);
        if (R_FAILED(rc) || !count || !released)
            break;
        for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
            if (released == &audio->buffers[i]) {
                audio->in_use[i] = false;
                break;
            }
        }
    }
}

void *n64_audio_create(void)
{
    if (R_FAILED(audoutInitialize()))
        return NULL;

    N64Audio *audio = (N64Audio *)calloc(1, sizeof(*audio));
    if (!audio) {
        audoutExit();
        return NULL;
    }

    audio->output_rate = audoutGetSampleRate();
    if (!audio->output_rate || audoutGetChannelCount() != 2u ||
        audoutGetPcmFormat() != PcmFormat_Int16) {
        free(audio);
        audoutExit();
        return NULL;
    }

    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
        audio->buffers[i].buffer = aligned_alloc(0x1000u, N64_AUDIO_BUFFER_SIZE);
        if (!audio->buffers[i].buffer) {
            for (unsigned j = 0; j < i; j++)
                free(audio->buffers[j].buffer);
            free(audio);
            audoutExit();
            return NULL;
        }
        memset(audio->buffers[i].buffer, 0, N64_AUDIO_BUFFER_SIZE);
        audio->buffers[i].buffer_size = N64_AUDIO_BUFFER_SIZE;
    }

    if (R_FAILED(audoutStartAudioOut())) {
        for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++)
            free(audio->buffers[i].buffer);
        free(audio);
        audoutExit();
        return NULL;
    }

    audio->started = true;
    return audio;
}

void n64_audio_destroy(void *opaque)
{
    N64Audio *audio = (N64Audio *)opaque;
    if (!audio)
        return;

    if (audio->started) {
        audoutStopAudioOut();
        bool flushed = false;
        audoutFlushAudioOutBuffers(&flushed);
        audoutExit();
    }
    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++)
        free(audio->buffers[i].buffer);
    free(audio);
}

static int16_t read_sample(const uint8_t *rdram, uint32_t mask,
                           uint32_t address, uint32_t frame, unsigned channel)
{
    uint32_t offset = (address + frame * 4u + channel * 2u) & mask;
    uint32_t next = (offset + 1u) & mask;
    return (int16_t)(((uint16_t)rdram[offset] << 8) | rdram[next]);
}

static int find_free_buffer(N64Audio *audio)
{
    n64_audio_poll(audio);
    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
        if (!audio->in_use[i])
            return (int)i;
    }
    return -1;
}

void n64_audio_submit_dma(void *opaque, const uint8_t *rdram, size_t rdram_size,
                          uint32_t address, uint32_t length,
                          uint32_t dacrate, uint8_t country_code)
{
    N64Audio *audio = (N64Audio *)opaque;
    if (!audio || !audio->started || !rdram || rdram_size < 4u || length < 4u)
        return;

    uint32_t input_frames = length / 4u;
    uint32_t source_rate = n64_audio_clock(country_code) / (dacrate + 1u);
    if (!source_rate)
        source_rate = audio->output_rate;

    if (audio->resample_source_rate != source_rate) {
        audio->resample_source_rate = source_rate;
        audio->resample_phase = 0;
    }

    /* Carry the fractional source position across AI DMA boundaries. Rounding
     * every descriptor independently accumulates sample-clock drift and can
     * create a discontinuity at each libdragon audio buffer boundary. */
    uint64_t step = ((uint64_t)source_rate << 32) / audio->output_rate;
    uint64_t input_limit = (uint64_t)input_frames << 32;
    if (audio->resample_phase >= input_limit) {
        audio->resample_phase -= input_limit;
        return;
    }
    uint64_t remaining_phase = input_limit - audio->resample_phase;
    uint64_t output_frames = (remaining_phase + step - 1u) / step;
    uint64_t initial_phase = audio->resample_phase;
    audio->resample_phase = initial_phase + output_frames * step - input_limit;
    uint32_t mask = (uint32_t)(rdram_size - 1u);
    uint64_t output_index = 0;

    while (output_index < output_frames) {
        int slot = find_free_buffer(audio);
        if (slot < 0)
            return;

        AudioOutBuffer *buffer = &audio->buffers[slot];
        int16_t *destination = (int16_t *)buffer->buffer;
        uint64_t chunk = output_frames - output_index;
        if (chunk > N64_AUDIO_BUFFER_FRAMES)
            chunk = N64_AUDIO_BUFFER_FRAMES;

        for (uint64_t i = 0; i < chunk; i++) {
            uint64_t position = initial_phase + (output_index + i) * step;
            uint32_t source_index = (uint32_t)(position >> 32);
            uint32_t fraction = (uint32_t)position;
            if (source_index >= input_frames)
                source_index = input_frames - 1u;
            uint32_t next_index = source_index + 1u < input_frames
                                      ? source_index + 1u : source_index;

            for (unsigned channel = 0; channel < 2u; channel++) {
                int32_t a = read_sample(rdram, mask, address, source_index, channel);
                int32_t b = read_sample(rdram, mask, address, next_index, channel);
                int64_t interpolated = (int64_t)a +
                    (((int64_t)(b - a) * fraction) >> 32);
                destination[i * 2u + channel] = (int16_t)interpolated;
            }
        }

        buffer->data_offset = 0;
        buffer->data_size = chunk * 4u;
        buffer->next = NULL;
        armDCacheFlush(buffer->buffer, N64_AUDIO_BUFFER_SIZE);
        if (R_FAILED(audoutAppendAudioOutBuffer(buffer)))
            return;
        audio->in_use[slot] = true;
        output_index += chunk;
    }

}
