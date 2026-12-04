#include "pt_freertos.h"

#include "pt_board3.h"

#if PT_RUNTIME == 5
#include "qpc.h"
#ifdef PT_QP_DIAGNOSTIC
void pt_qp_diagnostic_tick(BaseType_t *woken);
#endif
#endif

_Static_assert(1000U % PT_OS_HZ == 0, "OS tick must divide the 1 kHz HAL clock");

static bool scheduler_setup;
static unsigned os_ticks;
static uint32_t switches;
static uint32_t hook_max_us;

#if PT_RUNTIME == 5 && !PT_PORT_PROBE
static struct {
    const void *queue;
    volatile unsigned peak;
} monitored_queues[4];

void pt_rtos_queue_monitor(unsigned slot, const void *queue)
{
    monitored_queues[slot].queue = queue;
}

unsigned pt_rtos_queue_peak(unsigned slot)
{
    return monitored_queues[slot].peak;
}

void pt_rtos_queue_push(const void *queue, unsigned used)
{
    for (unsigned slot = 0; slot < sizeof monitored_queues / sizeof monitored_queues[0]; ++slot) {
        if (monitored_queues[slot].queue == queue) {
            if (used > monitored_queues[slot].peak) {
                monitored_queues[slot].peak = used;
            }
            return;
        }
    }
}
#endif

extern void xPortSysTickHandler(void);

uint32_t pt_rtos_clock(void)
{
    return pt_now_us();
}

void pt_rtos_trace(unsigned priority)
{
#ifdef PT_PENDSV_TIMING
    (void)priority;
#else
    const uint32_t task_pins = GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8;
    uint32_t active_pins = (priority & 7U) << 6;
    GPIOA->BSRR = active_pins | ((task_pins & ~active_pins) << 16);
#endif
    ++switches;
}

uint32_t pt_rtos_switches(void)
{
    return switches;
}

uint32_t pt_rtos_hook_max_us(void)
{
    return hook_max_us;
}

void pt_rtos_tick(void)
{
    HAL_IncTick();
    if (scheduler_setup && ++os_ticks == 1000U / PT_OS_HZ) {
        os_ticks = 0;
        uint32_t start = pt_now_us();
        xPortSysTickHandler();
        uint32_t duration = pt_now_us() - start;
        if (duration > hook_max_us) {
            hook_max_us = duration;
        }
    }
}

void vPortSetupTimerInterrupt(void)
{
    GPIO_InitTypeDef trace = {
        .Pin = GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8,
        .Mode = GPIO_MODE_OUTPUT_PP,
        .Pull = GPIO_NOPULL,
        .Speed = GPIO_SPEED_FREQ_LOW,
    };
    HAL_GPIO_Init(GPIOA, &trace);
    /* HAL already enabled SysTick at 1 kHz. The wrapper advances the kernel
       at its chosen divisor so HAL timeouts and GPIO timing stay in real ms. */
    scheduler_setup = true;
}

void vApplicationTickHook(void)
{
#if PT_RUNTIME == 5
    BaseType_t woken = pdFALSE;
    QF_TICK_FROM_ISR(&woken, NULL);
#ifdef PT_QP_DIAGNOSTIC
    pt_qp_diagnostic_tick(&woken);
#endif
    portYIELD_FROM_ISR(woken);
#endif
}

void pt_rtos_fault(const char *reason, const char *task)
{
    __disable_irq();
    const char *parts[] = {"FATAL ", reason, " ", task, "\r\n"};
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; ++i) {
        for (const char *next = parts[i]; *next; ++next) {
            while (!(USART2->ISR & USART_ISR_TXE_TXFNF)) {
            }
            USART2->TDR = (uint8_t)*next;
        }
    }
    for (;;) {
    }
}

void pt_kernel_assert(void)
{
    pt_rtos_fault("assert", "kernel");
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    pt_rtos_fault("stack", name ? name : "unknown");
}

#if configUSE_MALLOC_FAILED_HOOK
void vApplicationMallocFailedHook(void)
{
    pt_rtos_fault("heap", "kernel");
}
#endif
