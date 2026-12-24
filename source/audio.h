#pragma once

#include "machine.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool n64_audio_init(void);
void n64_audio_update(N64Machine *machine);
void n64_audio_reset(void);
void n64_audio_exit(void);

#ifdef __cplusplus
}
#endif
