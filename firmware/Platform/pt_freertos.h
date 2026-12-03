#ifndef PT_FREERTOS_H
#define PT_FREERTOS_H

#include "FreeRTOS.h"
#include "task.h"

void pt_rtos_tick(void);
void pt_rtos_fault(const char *reason, const char *task);
uint32_t pt_rtos_switches(void);
uint32_t pt_rtos_hook_max_us(void);
#ifdef PT_EXPERIMENT
_Noreturn void pt_rtos_experiment(void);
#endif

#endif
