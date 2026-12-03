#include "pt_qp_smoke.h"

#include <stdio.h>
#include "qpc.h"
#include "pt_board3.h"
#include "pt_freertos.h"

enum { BEACON = Q_USER_SIG, PING };
typedef struct {
    QActive super;
    QTimeEvt pulse;
} Beacon;

static Beacon controller;
static QActive sensor;
static QActive storage;
static QEvtPtr controller_queue[4], sensor_queue[4], storage_queue[4];
static StackType_t controller_stack[224], sensor_stack[160], storage_stack[160];
static const QEvt ping = QEVT_INITIALIZER(PING);

static void describe(void)
{
    TaskStatus_t tasks[4];
    UBaseType_t count = uxTaskGetSystemState(tasks, 4, NULL);
    for (UBaseType_t i = 0; i < count; ++i) {
        char line[78];
        snprintf(line, sizeof line, "EXP ao task=%s prio=%u free_words=%u\r\n",
                 tasks[i].pcTaskName, (unsigned)tasks[i].uxCurrentPriority,
                 (unsigned)tasks[i].usStackHighWaterMark);
        pt_serial_submit(line);
    }
}

static QState beacon_active(Beacon *me, const QEvt *e)
{
    if (e->sig != BEACON) {
        return Q_SUPER(&QHsm_top);
    }
    QACTIVE_POST(&sensor, &ping, me);
    QACTIVE_POST(&storage, &ping, me);
    describe();
    pt_serial_submit("EXP END\r\n");
    return Q_HANDLED();
}

static QState beacon_initial(Beacon *me, const QEvt *e)
{
    (void)e;
    QTimeEvt_armX(&me->pulse, 25U, 0U);
    return Q_TRAN(&beacon_active);
}

static QState receiver_active(QActive *me, const QEvt *e)
{
    if (e->sig == PING) {
        HAL_GPIO_TogglePin(GPIOB, me == &sensor ? GPIO_PIN_1 : GPIO_PIN_2);
        return Q_HANDLED();
    }
    return Q_SUPER(&QHsm_top);
}

static QState receiver_initial(QActive *me, const QEvt *e)
{
    (void)e;
    return Q_TRAN(&receiver_active);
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
    char reason[28];
    snprintf(reason, sizeof reason, "QP %d", (int)id);
    pt_rtos_fault(reason, module);
    for (;;) {
    }
}

_Noreturn void pt_qp_smoke(void)
{
    QF_init();
    QActive_ctor(&controller.super, Q_STATE_CAST(&beacon_initial));
    QTimeEvt_ctorX(&controller.pulse, &controller.super, BEACON, 0U);
    QActive_ctor(&sensor, Q_STATE_CAST(&receiver_initial));
    QActive_ctor(&storage, Q_STATE_CAST(&receiver_initial));
    QActive_setAttr(&controller.super, TASK_NAME_ATTR, "Control");
    QActive_setAttr(&sensor, TASK_NAME_ATTR, "Sensor");
    QActive_setAttr(&storage, TASK_NAME_ATTR, "Storage");
    QActive_start(&controller.super, 3U, controller_queue, Q_DIM(controller_queue),
                   controller_stack, sizeof controller_stack, NULL);
    QActive_start(&sensor, 5U, sensor_queue, Q_DIM(sensor_queue), sensor_stack, sizeof sensor_stack, NULL);
    QActive_start(&storage, 4U, storage_queue, Q_DIM(storage_queue), storage_stack, sizeof storage_stack, NULL);
    QF_run();
    pt_rtos_fault("scheduler", "QP");
    for (;;) {
    }
}
