#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

#ifndef PT_OS_HZ
#define PT_OS_HZ 1000U
#endif

#define configCPU_CLOCK_HZ                   48000000UL
#define configTICK_RATE_HZ                    PT_OS_HZ
#define configTICK_TYPE_WIDTH_IN_BITS         TICK_TYPE_WIDTH_32_BITS
#define configUSE_PREEMPTION                  1
#define configUSE_TIME_SLICING                0
#define configMAX_PRIORITIES                  8
#define configMINIMAL_STACK_SIZE              96
#define configMAX_TASK_NAME_LEN               8
#define configIDLE_SHOULD_YIELD               0
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configUSE_TICK_HOOK                   1
#define configUSE_IDLE_HOOK                   0
#define configUSE_TICKLESS_IDLE               0

#define configSUPPORT_STATIC_ALLOCATION       1
#define configKERNEL_PROVIDED_STATIC_MEMORY   1
#ifndef PT_DIAGNOSTIC_HEAP
#define configSUPPORT_DYNAMIC_ALLOCATION      0
#else
#define configSUPPORT_DYNAMIC_ALLOCATION      1
#define configTOTAL_HEAP_SIZE                 PT_DIAGNOSTIC_HEAP
#define configUSE_MALLOC_FAILED_HOOK          1
#endif
#ifndef PT_NO_STACK_GUARD
#define configCHECK_FOR_STACK_OVERFLOW        2
#endif

#define configUSE_MUTEXES                     1
#define configUSE_COUNTING_SEMAPHORES         1
#define configUSE_TASK_NOTIFICATIONS          1
#define configUSE_TIMERS                      0
#define configTIMER_TASK_STACK_DEPTH          configMINIMAL_STACK_SIZE
#define configUSE_TRACE_FACILITY              1
#define configGENERATE_RUN_TIME_STATS         1
#define configUSE_STATS_FORMATTING_FUNCTIONS  0
#define configCHECK_HANDLER_INSTALLATION      1
#define configENABLE_MPU                      0
#define configENABLE_FPU                      0

#define INCLUDE_vTaskDelay                    1
#define INCLUDE_xTaskDelayUntil               1
#define INCLUDE_uxTaskGetStackHighWaterMark   1
#define INCLUDE_xTaskGetCurrentTaskHandle     1
#if PT_RUNTIME == 5 && !PT_PORT_PROBE
#define INCLUDE_xTaskGetIdleTaskHandle        1
#endif
#define INCLUDE_vTaskSuspend                  1
#define INCLUDE_vTaskDelete                   1

void pt_kernel_assert(void);
uint32_t pt_rtos_clock(void);
void pt_rtos_trace(unsigned priority);

#define configASSERT(condition) do { if (!(condition)) { pt_kernel_assert(); } } while (0)
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() ((void)0)
#define portGET_RUN_TIME_COUNTER_VALUE() pt_rtos_clock()
#define traceTASK_SWITCHED_IN() pt_rtos_trace((unsigned)pxCurrentTCB->uxPriority)
#if PT_RUNTIME == 5 && !PT_PORT_PROBE
void pt_rtos_queue_push(const void *queue, unsigned used);
#define traceQUEUE_SEND(queue) pt_rtos_queue_push((queue), (unsigned)((queue)->uxMessagesWaiting + 1U))
#define traceQUEUE_SEND_FROM_ISR(queue) traceQUEUE_SEND(queue)
#endif

#define vPortSVCHandler SVC_Handler
#define xPortPendSVHandler PendSV_Handler
#define SysTick_Handler xPortSysTickHandler

#endif
