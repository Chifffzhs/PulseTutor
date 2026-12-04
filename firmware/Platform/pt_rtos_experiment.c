#include "pt_freertos.h"

#include <stdio.h>
#include "queue.h"
#include "semphr.h"
#include "pt_board3.h"

enum { MUTEX = 1, BINARY, STACK, STARVATION, QUEUE, HEAP };

static StaticTask_t task_memory[3];
static StackType_t task_stacks[3][256];

static void start_task(TaskFunction_t run, const char *name, unsigned prio, unsigned stack_words,
                       unsigned slot, void *argument)
{
    configASSERT(xTaskCreateStatic(run, name, stack_words, argument, prio,
                                   task_stacks[slot], &task_memory[slot]));
}

static void wait_for_us(uint32_t microseconds)
{
    uint32_t start = pt_now_us();
    while (pt_now_us() - start < microseconds) {
    }
}

static _Noreturn void done(void)
{
    pt_serial_submit("EXP END\r\n");
    vTaskSuspend(NULL);
    for (;;) {
    }
}

static StaticSemaphore_t gate_memory;
static SemaphoreHandle_t gate;

static void long_owner(void *context)
{
    (void)context;
    configASSERT(xSemaphoreTake(gate, 0));
    uint32_t work = 0;
    /* Fixed work in 100 us slices. A context switch cannot count as work. */
    while (work++ < 40U) {
        wait_for_us(100U);
    }
    configASSERT(xSemaphoreGive(gate));
    vTaskSuspend(NULL);
}

static void intermediate(void *context)
{
    (void)context;
    vTaskDelay(2U);
    wait_for_us(15000U);
    vTaskSuspend(NULL);
}

static void waiter(void *context)
{
    (void)context;
    vTaskDelay(1U);
    uint32_t since = pt_now_us();
    configASSERT(xSemaphoreTake(gate, portMAX_DELAY));
    uint32_t wait = pt_now_us() - since;
    configASSERT(xSemaphoreGive(gate));
    char line[81];
    snprintf(line, sizeof line, "EXP inversion type=%s wait_us=%lu\r\n",
             PT_EXPERIMENT == MUTEX ? "mutex" : "binary", (unsigned long)wait);
    pt_serial_submit(line);
    done();
}

static void stack_body(void *context)
{
    (void)context;
    volatile uint32_t frame[80];
    for (unsigned i = 0; i < 80; ++i) {
        frame[i] = UINT32_C(0x516bd200) + i;
    }
    vTaskDelay(5U);
    if (frame[0] == UINT32_C(0x516bd200)) {
        pt_serial_submit("EXP stack resumed\r\n");
    }
    done();
}

static void blocked_by_priority(void *context)
{
    (void)context;
    pt_serial_submit("EXP low ran\r\n");
    vTaskSuspend(NULL);
}

static TaskHandle_t observer_task;

static void observe_starvation(void *context)
{
    (void)context;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    TaskStatus_t tasks[4];
    uint32_t total;
    UBaseType_t count = uxTaskGetSystemState(tasks, 4, &total);
    for (UBaseType_t i = 0; i < count; ++i) {
        char line[92];
        snprintf(line, sizeof line, "EXP starvation task=%s cpu_us=%lu total_us=%lu\r\n",
                 tasks[i].pcTaskName, (unsigned long)tasks[i].ulRunTimeCounter,
                 (unsigned long)total);
        pt_serial_submit(line);
    }
    done();
}

static void starve(void *context)
{
    (void)context;
    wait_for_us(45000U);
    xTaskNotifyGive(observer_task);
    vTaskSuspend(NULL);
}

static uint8_t q_slots[4];
static StaticQueue_t q_storage;
static QueueHandle_t queue;

static void consume(void *context)
{
    (void)context;
    uint8_t value;
    unsigned received = 0;
    while (xQueueReceive(queue, &value, 5U) == pdPASS) {
        ++received;
        vTaskDelay(1U);
    }
    char line[55];
    snprintf(line, sizeof line, "EXP queue received=%u\r\n", received);
    pt_serial_submit(line);
    done();
}

static void flood(void *context)
{
    (void)context;
    unsigned refused = 0;
    for (uint8_t i = 0; i < 50U; ++i) {
        refused += xQueueSend(queue, &i, 0) == errQUEUE_FULL;
    }
    char line[65];
    snprintf(line, sizeof line, "EXP queue offered=50 capacity=4 refused=%u\r\n", refused);
    pt_serial_submit(line);
    vTaskSuspend(NULL);
}

#if configSUPPORT_DYNAMIC_ALLOCATION
static void heap(void *context)
{
    (void)context;
    void *warmup = pvPortMalloc(8);
    configASSERT(warmup);
    vPortFree(warmup);
    char line[60];
    snprintf(line, sizeof line, "EXP heap initial_bytes=%u\r\n", (unsigned)xPortGetFreeHeapSize());
    pt_serial_submit(line);
    vTaskDelay(8U);
    (void)xQueueCreate(8U, configTOTAL_HEAP_SIZE);
    done();
}
#endif

_Noreturn void pt_rtos_experiment(void)
{
    pt_serial_submit("EXP BOOT\r\n");
    switch (PT_EXPERIMENT) {
    case MUTEX:
    case BINARY:
        gate = PT_EXPERIMENT == MUTEX ? xSemaphoreCreateMutexStatic(&gate_memory)
                                    : xSemaphoreCreateBinaryStatic(&gate_memory);
        configASSERT(gate);
        if (PT_EXPERIMENT == BINARY) {
            configASSERT(xSemaphoreGive(gate));
        }
        start_task(waiter, "Wait", 5, 256, 2, NULL);
        start_task(intermediate, "Middle", 4, 128, 1, NULL);
        start_task(long_owner, "Owner", 2, 128, 0, NULL);
        break;
    case STACK:
        /* Leave a writable area beneath the test stack to isolate corruption. */
        configASSERT(xTaskCreateStatic(stack_body, "Small", 96, NULL, 5,
                                       &task_stacks[0][160], &task_memory[0]));
        break;
    case STARVATION:
        observer_task = xTaskCreateStatic(observe_starvation, "Observe", 256, NULL, 6,
                                          task_stacks[2], &task_memory[2]);
        configASSERT(observer_task);
        start_task(starve, "Spin", 5, 256, 0, NULL);
        start_task(blocked_by_priority, "Low", 2, 128, 1, NULL);
        break;
    case QUEUE:
        queue = xQueueCreateStatic(sizeof q_slots, 1, q_slots, &q_storage);
        configASSERT(queue);
        start_task(flood, "Flood", 5, 256, 0, NULL);
        start_task(consume, "Receive", 2, 256, 1, NULL);
        break;
#if configSUPPORT_DYNAMIC_ALLOCATION
    case HEAP:
        start_task(heap, "Heap", 5, 256, 0, NULL);
        break;
#endif
    default:
        pt_kernel_assert();
        break;
    }
    vTaskStartScheduler();
    pt_rtos_fault("scheduler", "experiment");
    for (;;) {
    }
}
