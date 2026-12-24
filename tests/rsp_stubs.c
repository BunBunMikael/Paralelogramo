#include "../source/rsp.h"

void n64_rsp_reset(void) {}
void n64_rsp_run_pending(N64Machine *machine, uint32_t instruction_budget)
{
    (void)machine;
    (void)instruction_budget;
}
