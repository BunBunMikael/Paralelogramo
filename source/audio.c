#include "audio.h"

#include <switch.h>
#include <malloc.h>
#include <string.h>

#define N64_AUDIO_OUTPUT_RATE 48000u
#define N64_AUDIO_FRAMES_PER_BUFFER 800u
#define N64_AUDIO_BUFFER_COUNT 3u
#define N64_AUDIO_BUFFER_SIZE 0x1000u

typedef struct {
    AudioOutBuffer output;
    int16_t *samples;
    bool queued;
} N64AudioBuffer;

static N64AudioBuffer buffers[N64_AUDIO_BUFFER_COUNT];
static bool audio_initialized;
static bool current_valid;
static bool next_valid;
static int16_t current_left, current_right;
static int16_t next_left, next_right;
static uint32_t resample_phase;
static uint32_t previous_source_rate;

static void reset_resampler(void)
{
    current_valid = false;
    next_valid = false;
    current_left = current_right = 0;
    next_left = next_right = 0;
    resample_phase = 0;
    previous_source_rate = 0;
}

bool n64_audio_init(void)
{
    if (audio_initialized)
        return true;
    if (R_FAILED(audoutInitialize()))
        return false;
    if (R_FAILED(audoutStartAudioOut())) {
        audoutExit();
        return false;
    }
    memset(buffers, 0, sizeof(buffers));
    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
        buffers[i].samples = (int16_t *)memalign(0x1000u, N64_AUDIO_BUFFER_SIZE);
        if (!buffers[i].samples) {
            for (unsigned j = 0; j < i; j++)
                free(buffers[j].samples);
            audoutStopAudioOut();
            audoutExit();
            return false;
        }
        memset(buffers[i].samples, 0, N64_AUDIO_BUFFER_SIZE);
        buffers[i].output.buffer = buffers[i].samples;
        buffers[i].output.buffer_size = N64_AUDIO_BUFFER_SIZE;
        buffers[i].output.data_size = N64_AUDIO_FRAMES_PER_BUFFER * 2u * sizeof(int16_t);
        buffers[i].output.data_offset = 0;
    }
    reset_resampler();
    audio_initialized = true;
    return true;
}

static bool source_pop(N64Machine *machine, int16_t *left, int16_t *right)
{
    return n64_machine_audio_pop(machine, left, right);
}

static void ensure_samples(N64Machine *machine)
{
    if (!current_valid)
        current_valid = source_pop(machine, &current_left, &current_right);
    if (!next_valid)
        next_valid = source_pop(machine, &next_left, &next_right);
}

static void fill_buffer(N64Machine *machine, int16_t *output)
{
    uint32_t source_rate = n64_machine_audio_sample_rate(machine);
    if (source_rate != previous_source_rate) {
        reset_resampler();
        previous_source_rate = source_rate;
    }
    if (!source_rate || source_rate > 192000u) {
        memset(output, 0, N64_AUDIO_FRAMES_PER_BUFFER * 2u * sizeof(int16_t));
        return;
    }

    for (unsigned i = 0; i < N64_AUDIO_FRAMES_PER_BUFFER; i++) {
        ensure_samples(machine);
        int32_t left = current_valid ? current_left : 0;
        int32_t right = current_valid ? current_right : 0;
        if (current_valid && next_valid) {
            left += (int32_t)(((int64_t)(next_left - current_left) * resample_phase) /
                              N64_AUDIO_OUTPUT_RATE);
            right += (int32_t)(((int64_t)(next_right - current_right) * resample_phase) /
                               N64_AUDIO_OUTPUT_RATE);
        }
        output[i * 2u] = (int16_t)left;
        output[i * 2u + 1u] = (int16_t)right;

        resample_phase += source_rate;
        while (resample_phase >= N64_AUDIO_OUTPUT_RATE) {
            resample_phase -= N64_AUDIO_OUTPUT_RATE;
            if (next_valid) {
                current_left = next_left;
                current_right = next_right;
                current_valid = true;
            } else {
                current_valid = false;
            }
            next_valid = source_pop(machine, &next_left, &next_right);
        }
    }
}

void n64_audio_update(N64Machine *machine)
{
    if (!audio_initialized || !machine)
        return;

    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
        if (buffers[i].queued) {
            bool contains = true;
            if (R_SUCCEEDED(audoutContainsAudioOutBuffer(&buffers[i].output, &contains)) && !contains)
                buffers[i].queued = false;
        }
        if (!buffers[i].queued) {
            fill_buffer(machine, buffers[i].samples);
            armDCacheFlush(buffers[i].samples, N64_AUDIO_BUFFER_SIZE);
            if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&buffers[i].output)))
                buffers[i].queued = true;
            break;
        }
    }
}

void n64_audio_reset(void)
{
    if (!audio_initialized)
        return;
    bool flushed = false;
    (void)audoutFlushAudioOutBuffers(&flushed);
    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++)
        buffers[i].queued = false;
    reset_resampler();
}

void n64_audio_exit(void)
{
    if (!audio_initialized)
        return;
    (void)audoutStopAudioOut();
    audoutExit();
    for (unsigned i = 0; i < N64_AUDIO_BUFFER_COUNT; i++) {
        free(buffers[i].samples);
        buffers[i].samples = NULL;
    }
    memset(buffers, 0, sizeof(buffers));
    reset_resampler();
    audio_initialized = false;
}
