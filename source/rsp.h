#pragma once

#include <stdint.h>
#include "machine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Runs a submitted SP task for up to instruction_budget RSP instructions.
 * The RSP remains active across calls if it has not reached HALT/BREAK. */
void n64_rsp_reset(void);
void n64_rsp_run_pending(N64Machine *machine, uint32_t instruction_budget);

#ifdef __cplusplus
}
#endif
