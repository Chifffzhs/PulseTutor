/* Isolated experiments. The product target never links this translation unit. */
#include "pt_qp_smoke.h"

#include "pt_board3.h"
#include "pt_freertos.h"
#include "qpc.h"
#include "semphr.h"
#include <stdio.h>

enum { START = Q_USER_SIG, PING, REQ, REPLY, LIMIT, WORK, ALARM, REPORT };
enum { QUEUE_MARGIN = 1, QUEUE_STRICT, POOL_MARGIN, POOL_STRICT, SPLIT,
       BLOCK, LONG, STARVE, STACK, OWNER, MUTEX, CONTROL_LONG };

typedef struct {
    QActive super;
    QTimeEvt timer;
    QTimeEvt begin;
    QTimeEvt deadline;
    unsigned completed;
    unsigned steps;
    uint32_t started;
    bool expired;
} Probe;

typedef struct { QEvt super; uint32_t value; } Payload;

static Probe control;
static Probe worker;
static Probe medium;
static QEvtPtr control_queue[8], worker_queue[4], medium_queue[4];
static StackType_t control_stack[256], worker_stack[256], medium_stack[192];
static QF_MPOOL_EL(Payload) pool[1];
static StaticSemaphore_t lock_memory;
static SemaphoreHandle_t lock;
static const QEvt ping_event = QEVT_INITIALIZER(PING);
static const QEvt request = QEVT_INITIALIZER(REQ);
static const QEvt reply = QEVT_INITIALIZER(REPLY);
static const QEvt work = QEVT_INITIALIZER(WORK);
static const QEvt alarm = QEVT_INITIALIZER(ALARM);
static const QEvt report = QEVT_INITIALIZER(REPORT);
static volatile unsigned flood_requested;
static volatile unsigned accepted;
static volatile unsigned refused;
static volatile unsigned min_free;
static bool alarm_seen;
static bool reply_seen;

static void burn(uint32_t us)
{
    uint32_t start = pt_now_us();
    while (pt_now_us() - start < us) {
    }
}

static void result(const char *label, uint32_t a, uint32_t b, uint32_t c)
{
    char line[104];
    snprintf(line, sizeof line, "EXP %s a=%lu b=%lu c=%lu\r\n", label,
             (unsigned long)a, (unsigned long)b, (unsigned long)c);
    pt_serial_submit(line);
}

static void end(void)
{
    pt_serial_submit("EXP END\r\n");
}

void pt_qp_diagnostic_tick(BaseType_t *woken)
{
    if (!flood_requested) {
        return;
    }
    flood_requested = 0;
    if (PT_QP_DIAGNOSTIC == QUEUE_MARGIN || PT_QP_DIAGNOSTIC == QUEUE_STRICT) {
        for (unsigned i = 0; i < 50U; ++i) {
            if (PT_QP_DIAGNOSTIC == QUEUE_STRICT) {
                QACTIVE_POST_FROM_ISR(&worker.super, &ping_event, woken, NULL);
            } else if (QACTIVE_POST_X_FROM_ISR(&worker.super, &ping_event, 1U, woken, NULL)) {
                ++accepted;
            } else {
                ++refused;
            }
        }
    } else if (PT_QP_DIAGNOSTIC == POOL_MARGIN) {
        for (unsigned i = 0; i < 4U; ++i) {
            Payload *event;
            Q_NEW_X_FROM_ISR(event, Payload, 0U, PING);
            if (event) {
                event->value = i;
                QACTIVE_POST_FROM_ISR(&worker.super, &event->super, woken, NULL);
                ++accepted;
                min_free = 0U;
            } else {
                ++refused;
            }
        }
    } else if (PT_QP_DIAGNOSTIC == CONTROL_LONG) {
        QACTIVE_POST_FROM_ISR(&control.super, &alarm, woken, NULL);
    } else {
        QACTIVE_POST_FROM_ISR(&worker.super, &alarm, woken, NULL);
    }
}

static QState probe_active(Probe *me, const QEvt *e)
{
    if (e->sig == PING) {
        ++me->completed;
        return Q_HANDLED();
    }
    if (e->sig == START) {
        if (me == &medium) {
            burn(15000U);
        } else if (me == &worker) {
            if (PT_QP_DIAGNOSTIC == MUTEX) {
                configASSERT(xSemaphoreTake(lock, 0U));
            }
            me->steps = 40U;
            QACTIVE_POST(&me->super, &work, me);
        } else if (PT_QP_DIAGNOSTIC <= POOL_MARGIN) {
            flood_requested = 1U;
            QTimeEvt_armX(&me->timer, 12U, 0U);
        } else if (PT_QP_DIAGNOSTIC == POOL_STRICT) {
            Payload *first = Q_NEW(Payload, PING);
            first->value = 1;
            QACTIVE_POST(&worker.super, &first->super, me);
            (void)Q_NEW(Payload, PING);
        } else if (PT_QP_DIAGNOSTIC == STACK) {
            volatile uint32_t data[95];
            for (unsigned i = 0; i < Q_DIM(data); ++i) {
                data[i] = i + 1U;
            }
            QACTIVE_POST(&me->super, &report, me);
            min_free = data[94];
        } else if (PT_QP_DIAGNOSTIC == STARVE) {
            me->steps = 450U;
            QACTIVE_POST(&worker.super, &ping_event, me);
            QACTIVE_POST(&me->super, &work, me);
        } else if (PT_QP_DIAGNOSTIC == OWNER || PT_QP_DIAGNOSTIC == MUTEX) {
            me->started = pt_now_us();
            if (PT_QP_DIAGNOSTIC == MUTEX) {
                configASSERT(xSemaphoreTake(lock, portMAX_DELAY));
                result("inversion-mutex", pt_now_us() - me->started, 40U, 0U);
                configASSERT(xSemaphoreGive(lock));
                end();
            } else {
                QACTIVE_POST(&worker.super, &request, me);
            }
        } else if (PT_QP_DIAGNOSTIC == CONTROL_LONG) {
            me->started = pt_now_us();
            QTimeEvt_armX(&me->deadline, 4U, 0U);
            flood_requested = 1U;
            burn(30000U);
        } else {
            me->started = pt_now_us();
            QTimeEvt_armX(&me->deadline, 4U, 0U);
            QACTIVE_POST(&worker.super, &request, me);
        }
        return Q_HANDLED();
    }
    if (e->sig == REQ) {
        me->started = pt_now_us();
        if (PT_QP_DIAGNOSTIC == OWNER) {
            result("inversion-owner", pt_now_us() - control.started, me->steps, 0U);
            QACTIVE_POST(&control.super, &reply, me);
        } else if (PT_QP_DIAGNOSTIC == BLOCK) {
            flood_requested = 1U;
            for (unsigned i = 0; i < 6U; ++i) {
                vTaskDelay(1U);
            }
            QACTIVE_POST(&control.super, &reply, me);
        } else if (PT_QP_DIAGNOSTIC == LONG) {
            flood_requested = 1U;
            burn(30000U);
            QACTIVE_POST(&control.super, &reply, me);
        } else {
            flood_requested = 1U;
            me->steps = 8U;
            QTimeEvt_armX(&me->timer, 1U, 1U);
        }
        return Q_HANDLED();
    }
    if (e->sig == WORK) {
        burn(100U);
        if (--me->steps) {
            QACTIVE_POST(&me->super, &work, me);
        } else if (PT_QP_DIAGNOSTIC == STARVE) {
            result("starve", me->completed, worker.completed, 450U);
            QACTIVE_POST(&medium.super, &report, me);
        } else if (PT_QP_DIAGNOSTIC == MUTEX) {
            configASSERT(xSemaphoreGive(lock));
        }
        return Q_HANDLED();
    }
    if (e->sig == LIMIT) {
        me->expired = true;
        result("timeout", pt_now_us() - me->started, 4U, 0U);
        if (PT_QP_DIAGNOSTIC == CONTROL_LONG && alarm_seen) {
            end();
        }
        return Q_HANDLED();
    }
    if (e->sig == ALARM) {
        result("alarm", pt_now_us() - me->started, (uint32_t)uxQueueMessagesWaiting(me->super.eQueue), 0U);
        alarm_seen = true;
        if (reply_seen || (PT_QP_DIAGNOSTIC == CONTROL_LONG && me->expired)) {
            end();
        }
        return Q_HANDLED();
    }
    if (e->sig == REPLY) {
        result("reply", pt_now_us() - me->started, me->expired, worker.completed);
        reply_seen = true;
        if (alarm_seen || PT_QP_DIAGNOSTIC == OWNER) {
            end();
        }
        return Q_HANDLED();
    }
    if (e->sig == REPORT) {
        if (PT_QP_DIAGNOSTIC == SPLIT && me == &worker) {
            if (--me->steps == 0U) {
                QTimeEvt_disarm(&me->timer);
                QACTIVE_POST(&control.super, &reply, me);
            }
        } else if (PT_QP_DIAGNOSTIC == STARVE) {
            TaskStatus_t tasks[4];
            uint32_t total;
            UBaseType_t count = uxTaskGetSystemState(tasks, 4U, &total);
            for (UBaseType_t i = 0; i < count; ++i) {
                result(tasks[i].pcTaskName, tasks[i].ulRunTimeCounter, total, 0U);
            }
            end();
        } else {
            result("pressure", accepted, refused, worker.completed);
            if (PT_QP_DIAGNOSTIC == POOL_MARGIN) {
                result("pool", min_free, QF_getPoolFree(1), 1U);
            }
            end();
        }
        return Q_HANDLED();
    }
    return Q_SUPER(&QHsm_top);
}

static QState probe_initial(Probe *me, const QEvt *e)
{
    (void)e;
    if (me == &control) {
        QTimeEvt_armX(&me->begin, 12U, 0U);
    } else if (me == &worker && (PT_QP_DIAGNOSTIC == OWNER || PT_QP_DIAGNOSTIC == MUTEX)) {
        QTimeEvt_armX(&me->begin, 11U, 0U);
    } else if (me == &medium && (PT_QP_DIAGNOSTIC == OWNER || PT_QP_DIAGNOSTIC == MUTEX)) {
        QTimeEvt_armX(&me->begin, 13U, 0U);
    }
    return Q_TRAN(&probe_active);
}

void QF_onStartup(void)
{
    pt_serial_submit("EXP BOOT\r\n");
}

void QF_onCleanup(void)
{
}

Q_NORETURN Q_onError(const char *module, int_t id)
{
    char reason[24];
    snprintf(reason, sizeof reason, "QP %d", (int)id);
    pt_rtos_fault(reason, module);
    for (;;) {
    }
}

_Noreturn void pt_qp_smoke(void)
{
    QF_init();
    QF_poolInit(pool, sizeof pool, sizeof(Payload));
    QActive_ctor(&control.super, Q_STATE_CAST(&probe_initial));
    QActive_ctor(&worker.super, Q_STATE_CAST(&probe_initial));
    QActive_ctor(&medium.super, Q_STATE_CAST(&probe_initial));
    QTimeEvt_ctorX(&control.timer, &control.super, REPORT, 0U);
    QTimeEvt_ctorX(&control.begin, &control.super, START, 0U);
    QTimeEvt_ctorX(&control.deadline, &control.super, LIMIT, 0U);
    QTimeEvt_ctorX(&worker.timer, &worker.super, REPORT, 0U);
    QTimeEvt_ctorX(&worker.begin, &worker.super, START, 0U);
    QTimeEvt_ctorX(&medium.begin, &medium.super, START, 0U);
    QActive_setAttr(&control.super, TASK_NAME_ATTR, "Control");
    QActive_setAttr(&worker.super, TASK_NAME_ATTR, "Worker");
    QActive_setAttr(&medium.super, TASK_NAME_ATTR, "Middle");
    QActive_start(&control.super, 5U, control_queue, Q_DIM(control_queue),
                  PT_QP_DIAGNOSTIC == STACK ? &control_stack[160] : control_stack,
                  PT_QP_DIAGNOSTIC == STACK ? 96U * sizeof(StackType_t) : sizeof control_stack, NULL);
    QActive_start(&worker.super, 2U,
                  worker_queue, Q_DIM(worker_queue), worker_stack, sizeof worker_stack, NULL);
    QActive_start(&medium.super, 4U, medium_queue, Q_DIM(medium_queue), medium_stack,
                  sizeof medium_stack, NULL);
    if (PT_QP_DIAGNOSTIC == MUTEX) {
        lock = xSemaphoreCreateMutexStatic(&lock_memory);
        configASSERT(lock);
    }
    QF_run();
    pt_rtos_fault("scheduler", "QP");
    for (;;) {
    }
}
