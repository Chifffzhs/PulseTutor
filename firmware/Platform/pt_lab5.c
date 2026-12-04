#include <string.h>

#include "qpc.h"
#if PT_QP_COMPARE_MUTEX
#include "semphr.h"
#endif
#include "pt_board3.h"
#include "pt_format.h"
#include "pt_freertos.h"
#include "pt_i2c_gpio.h"
#include "pt_lab3.h"

enum {
    CONTROL_TICK = Q_USER_SIG, SENSOR_TICK, I2C_STEP, SAMPLE, RX_READY,
    CONSOLE_TICK, COMMAND, PRINT, SAVE, FLASH_STEP, FLASH_POLL, SAVED, SENSOR_PERIOD
};

typedef struct {
    QEvt super;
    union {
        struct { uint32_t at; char text[32]; } command;
        struct { uint32_t at; uint32_t us; PtAccel value; PtIo status; int32_t low; int32_t high; uint32_t wait; } sample;
        struct { uint32_t id; uint32_t us; PtFlashResult flash; bool ok; } saved;
        PtAttempt attempt;
        uint16_t adc;
    } data;
} DataEvt;

typedef struct { QEvt super; char text[176]; } PrintEvt;

typedef struct {
    uint32_t count;
    uint32_t minimum;
    uint32_t maximum;
    uint64_t total;
} Counter;

typedef struct {
    uint32_t next;
    uint32_t last;
    uint32_t missed;
    int32_t low;
    int32_t high;
} Periodic;

typedef struct {
    QActive super;
    QTimeEvt timer;
    PtRound round;
    PtTapFilter tap;
    PtTempoFilter tempo;
    PtAccelFilter motion;
    PtImuHealth health;
    PtAttempt recent[PT_RECENT_ATTEMPTS];
    PtAttempt exported[PT_RECENT_ATTEMPTS];
    Periodic tap_period, cue_period, adc_period;
    uint32_t next_attempt;
    uint32_t beat;
    uint32_t load_at;
    uint32_t work;
    uint32_t dropped;
    uint32_t adc_at;
    uint32_t adc_deadline;
    uint32_t imu_at;
    int32_t imu_jitter_low;
    int32_t imu_jitter_high;
    uint32_t sensor_wait_max;
    Counter counters[8];
    uint8_t recent_count;
    uint8_t export_count;
    uint8_t export_slot;
    uint8_t score_slot;
    uint8_t stat;
    bool export_open;
    bool saving;
    bool saved;
    bool adc_pending;
} Controller;

typedef struct {
    QActive super;
    QTimeEvt timer;
    QTimeEvt transfer_tick;
    PtI2cTransfer transfer;
    Periodic release;
    uint32_t timestamp;
    uint32_t time_us;
    uint32_t wait_us;
    uint8_t init_step;
    uint8_t failures;
    uint8_t period;
} Sensor;

typedef struct {
    QActive super;
    QTimeEvt timer;
    PtFlash flash;
    PtJournal journal;
    PtJournalWrite write;
    uint32_t started;
    uint32_t deadline;
} Storage;

typedef struct {
    QActive super;
    QTimeEvt timer;
    QEQueue deferred;
    QEvtPtr backlog[8];
    const PrintEvt *pending;
    char command[32];
    unsigned length;
    bool invalid;
    uint8_t metric_next;
    bool metric_stack;
    bool metric_pending;
} Console;

static Controller controller;
static Sensor sensor;
static Storage storage;
static Console console;

static QEvtPtr control_queue[10], sensor_queue[6], storage_queue[4], console_queue[8];
static StackType_t control_stack[344], sensor_stack[146], storage_stack[144], console_stack[144];
static QF_MPOOL_EL(DataEvt) data_pool[10];
static QF_MPOOL_EL(PrintEvt) print_pool[6];
static const QEvt flash_step = QEVT_INITIALIZER(FLASH_STEP);
static const QEvt rx_ready = QEVT_INITIALIZER(RX_READY);
static volatile bool ports_ready;
static volatile uint32_t isr_refused, console_refused, sensor_refused;
#if PT_QP_COMPARE_MUTEX
/* Comparison only: impose contention between otherwise independent peripherals. */
static StaticSemaphore_t comparison_lock_memory;
static SemaphoreHandle_t comparison_lock;

static void comparison_take(void)
{
    configASSERT(xSemaphoreTake(comparison_lock, portMAX_DELAY));
}

static void comparison_give(void)
{
    configASSERT(xSemaphoreGive(comparison_lock));
}
#endif

static void counter_add(Counter *counter, uint32_t value)
{
    if (!counter->count || value < counter->minimum) {
        counter->minimum = value;
    }
    if (value > counter->maximum) {
        counter->maximum = value;
    }
    ++counter->count;
    counter->total += value;
}

static bool log_line(const char *line)
{
    PrintEvt *message = Q_NEW_X(PrintEvt, 0, PRINT);
    if (!message) {
        return false;
    }
    size_t length = strlen(line) + 1U;
    memcpy(message->text, line, length);
    return QACTIVE_POST_X(&console.super, &message->super, 2, NULL);
}

static void report(Controller *me, const char *line)
{
    if (!log_line(line)) {
        ++me->dropped;
    }
}

static uint32_t period_ticks(uint32_t milliseconds)
{
    const uint32_t tick_ms = 1000U / PT_OS_HZ;
    return (milliseconds + tick_ms - 1U) / tick_ms;
}

static bool release(Periodic *task, uint32_t now, uint32_t fine, uint32_t period)
{
    int32_t lateness = (int32_t)(now - task->next);
    if (lateness < 0) {
        return false;
    }
    uint32_t skipped = (uint32_t)lateness / period;
    task->missed += skipped;
    task->next += (skipped + 1U) * period;
    if (task->last) {
        int32_t jitter = (int32_t)(fine - task->last) - (int32_t)(period * 1000U);
        if (jitter < task->low) {
            task->low = jitter;
        }
        if (jitter > task->high) {
            task->high = jitter;
        }
    }
    task->last = fine;
    return true;
}

static void sample_button(Controller *me, uint32_t now)
{
    uint32_t edge;
    bool high = (GPIOB->IDR & GPIO_PIN_0) != 0;
    if (pt_tap_sample(&me->tap, high, now, &edge)) {
        GPIOA->BSRR = (GPIOA->ODR & GPIO_PIN_4) ? GPIO_PIN_4 << 16 : GPIO_PIN_4;
        pt_round_tap(&me->round, edge);
        char line[68];
        pt_format(line, sizeof line, "TAP edge=%lu accepted=%lu\r\n", (unsigned long)edge, (unsigned long)now);
        report(me, line);
    }
}

static void sample_cue(Controller *me, uint32_t now)
{
    PtRoundTick tick = pt_round_tick(&me->round, now);
    if (tick.led_changed) {
        GPIOA->BSRR = me->round.led ? GPIO_PIN_5 : GPIO_PIN_5 << 16;
    }
    if (tick.cue_changed) {
        char line[96];
        pt_format(line, sizeof line, "CUE id=%lu beat=%u due_ms=%lu at_ms=%lu edge=%u\r\n",
                 (unsigned long)me->round.attempt.id, (unsigned)tick.next_cue,
                 (unsigned long)tick.planned_ms, (unsigned long)now, (unsigned)tick.led_changed);
        report(me, line);
    }
}

static void accept_sample(Controller *me, const DataEvt *message)
{
    PtIo status = message->data.sample.status;
    if (status == PT_IO_OK) {
        if (me->imu_at == 0U) {
            me->imu_at = message->data.sample.at;
        }
        uint8_t mask = me->round.motion_mask;
        pt_round_accel(&me->round, pt_accel_sample(&me->motion, message->data.sample.value), message->data.sample.at);
        if (mask != me->round.motion_mask) {
            char line[75];
            pt_format(line, sizeof line, "MOTION id=%lu mask=%u t_ms=%lu\r\n",
                     (unsigned long)me->round.attempt.id, (unsigned)me->round.motion_mask,
                     (unsigned long)HAL_GetTick());
            report(me, line);
        }
    } else if (me->health.error_run >= 2U) {
        me->motion = (PtAccelFilter){0};
    }
    if (pt_imu_health(&me->health, status)) {
        char line[88];
        pt_format(line, sizeof line, "IMU t_ms=%lu available=%u cause=%s\r\n",
                 (unsigned long)message->data.sample.at, (unsigned)me->health.available, pt_io_name(status));
        report(me, line);
        if (!me->health.available && (me->round.phase == PT_COUNT_IN || me->round.phase == PT_PLAY)) {
            pt_round_abort(&me->round);
            GPIOA->BSRR = GPIO_PIN_5 << 16;
            report(me, "ABORT sensor\r\n");
        }
    }
    counter_add(&me->counters[3], message->data.sample.us);
    me->work += message->data.sample.us;
    me->imu_jitter_low = message->data.sample.low;
    me->imu_jitter_high = message->data.sample.high;
    if (message->data.sample.wait > me->sensor_wait_max) {
        me->sensor_wait_max = message->data.sample.wait;
    }
}

static bool print_slot(const char *prefix, const PtAttempt *attempt, uint8_t index)
{
    PtHit kind = (PtHit)attempt->hit[index];
    char offset[8] = "";
    if (kind == PT_ON || kind == PT_EARLY || kind == PT_LATE) {
        pt_format(offset, sizeof offset, "%d", attempt->offset_ms[index]);
    }
    char line[84];
    pt_format(line, sizeof line, "%s%lu,%u,%s,%s,%u,%u\r\n", prefix,
             (unsigned long)attempt->id, (unsigned)index + 1, offset, pt_hit_name(kind),
             (unsigned)attempt->bpm, kind == PT_MOTION);
    return log_line(line);
}

static void print_summary(Controller *me)
{
    PtAttempt *attempt = &me->round.attempt;
    uint8_t bins[PT_MOTION + 1] = {0};
    unsigned sum = 0;
    for (unsigned i = 0; i < PT_SLOTS; ++i) {
        PtHit kind = (PtHit)attempt->hit[i];
        ++bins[kind];
        if (kind == PT_ON || kind == PT_EARLY || kind == PT_LATE) {
            int offset = attempt->offset_ms[i];
            sum += (unsigned)(offset < 0 ? -offset : offset);
        }
    }
    unsigned hits = bins[PT_ON] + bins[PT_EARLY] + bins[PT_LATE];
    char mean[16] = "";
    if (hits) {
        unsigned centi = (sum * 100 + hits / 2) / hits;
        pt_format(mean, sizeof mean, "%u.%02u", centi / 100, centi % 100);
    }
    char line[132];
    pt_format(line, sizeof line, "SUMMARY id=%lu on=%u early=%u late=%u miss=%u motion=%u extra=%u mae_ms=%s saved=%u\r\n",
             (unsigned long)attempt->id, bins[PT_ON], bins[PT_EARLY], bins[PT_LATE],
             bins[PT_MISS], bins[PT_MOTION], (unsigned)attempt->extras, mean, (unsigned)me->saved);
    if (log_line(line)) {
        me->score_slot = 0;
        me->saving = false;
        pt_round_abort(&me->round);
    }
}

static void score_step(Controller *me)
{
    if (!me->saving) {
        DataEvt *request = Q_NEW_X(DataEvt, 1, SAVE);
        if (request) {
            request->data.attempt = me->round.attempt;
            me->saving = QACTIVE_POST_X(&storage.super, &request->super, 0, me);
        }
    } else if (me->score_slot > PT_SLOTS) {
        print_summary(me);
    } else if (me->score_slot && print_slot("", &me->round.attempt, me->score_slot - 1U)) {
        ++me->score_slot;
    }
}

static void accept_saved(Controller *me, const DataEvt *message)
{
    if (me->round.phase != PT_SCORE || !me->saving || me->round.attempt.id != message->data.saved.id) {
        return;
    }
    me->saved = message->data.saved.ok;
    uint32_t time = message->data.saved.us;
    PtFlashResult flash = message->data.saved.flash;
    char line[120];
    pt_format(line, sizeof line, "STORE id=%lu ok=%u time_us=%lu offset=%lu op=%u status=%u flags=%lx\r\n",
             (unsigned long)me->round.attempt.id, (unsigned)me->saved, (unsigned long)time,
             (unsigned long)flash.offset, (unsigned)flash.operation, (unsigned)flash.status,
             (unsigned long)flash.error_flags);
    report(me, line);
    if (me->saved) {
        if (me->recent_count < PT_RECENT_ATTEMPTS) {
            ++me->recent_count;
        }
        memmove(me->recent + 1, me->recent, sizeof me->recent[0] * (me->recent_count - 1U));
        me->recent[0] = me->round.attempt;
    }
    counter_add(&me->counters[5], time);
    me->score_slot = 1;
}

static void history_step(Controller *me)
{
    if (!me->export_open) {
        return;
    }
    if (me->export_count == 0U) {
        if (log_line("HISTORY END\r\n")) {
            me->export_open = false;
        }
    } else if (print_slot("HIST ", &me->exported[me->export_count - 1], me->export_slot)) {
        if (++me->export_slot == PT_SLOTS) {
            me->export_slot = 0;
            --me->export_count;
        }
    }
}

static void kernel_metric_step(Console *me)
{
    const TaskHandle_t tasks[] = {
        controller.super.thread, console.super.thread, sensor.super.thread,
        storage.super.thread, xTaskGetIdleTaskHandle()
    };
    char line[108];
    if (me->metric_next < Q_DIM(tasks)) {
        TaskStatus_t task;
        vTaskGetInfo(tasks[me->metric_next], &task, me->metric_stack, eReady);
        if (me->metric_stack) {
            pt_format(line, sizeof line, "STACK task=%s free_words=%u\r\n",
                      task.pcTaskName, (unsigned)task.usStackHighWaterMark);
        } else {
            pt_format(line, sizeof line, "TASK name=%s prio=%u elapsed_us=%lu\r\n",
                      task.pcTaskName, (unsigned)task.uxCurrentPriority, (unsigned long)task.ulRunTimeCounter);
        }
        if (pt_serial_submit(line)) {
            ++me->metric_next;
        }
    } else {
        pt_format(line, sizeof line, "KERNEL t_us=%lu switches=%lu tick_hz=%u tick_max_us=%lu msp_peak=%lu\r\n",
                  (unsigned long)pt_now_us(), (unsigned long)pt_rtos_switches(), (unsigned)PT_OS_HZ,
                  (unsigned long)pt_rtos_hook_max_us(), (unsigned long)pt_stack_used());
        if (pt_serial_submit(line)) {
            me->metric_pending = false;
        }
    }
}

static void command(Controller *me, const DataEvt *message)
{
    const char *line = message->data.command.text;
    if (!strcmp(line, "STATUS")) {
        char reply[130];
        pt_format(reply, sizeof reply, "STATUS state=%s bpm=%u locked=%u imu=%u records=%u t_ms=%lu reply_us=%lu\r\n",
                 pt_phase_name(me->round.phase), (unsigned)me->tempo.bpm,
                 me->round.phase == PT_IDLE ? 0U : (unsigned)me->round.attempt.bpm,
                 (unsigned)me->health.available, me->recent_count, (unsigned long)HAL_GetTick(),
                 (unsigned long)(pt_now_us() - message->data.command.at));
        report(me, reply);
    } else if (!strcmp(line, "START")) {
        if (me->round.phase != PT_IDLE) {
            report(me, "ERR busy\r\n");
        } else if (!me->health.available || me->tempo.count < 5U) {
            report(me, "ERR inputs\r\n");
        } else if (pt_round_start(&me->round, me->next_attempt, me->tempo.bpm, HAL_GetTick())) {
            ++me->next_attempt;
            report(me, "OK START\r\n");
        } else {
            report(me, "ERR attempt_id\r\n");
        }
    } else if (!strcmp(line, "ABORT")) {
        if (me->round.phase == PT_COUNT_IN || me->round.phase == PT_PLAY) {
            pt_round_abort(&me->round);
            GPIOA->BSRR = GPIO_PIN_5 << 16;
            report(me, "OK ABORT\r\n");
        } else {
            report(me, "ERR idle\r\n");
        }
    } else if (!strcmp(line, "HISTORY")) {
        if (me->export_open) {
            report(me, "ERR history_busy\r\n");
        } else if (!me->recent_count) {
            report(me, "HISTORY EMPTY\r\n");
        } else if (log_line("HISTORY BEGIN\r\n")) {
            memcpy(me->exported, me->recent, sizeof me->exported);
            me->export_count = me->recent_count;
            me->export_slot = 0;
            me->export_open = true;
        }
    } else if (!strcmp(line, "HELP")) {
        report(me, "HELP STATUS START ABORT HISTORY STATS STRESS=2..10 TASKS STACK QSTAT\r\n");
    } else if (!strcmp(line, "STATS")) {
        me->stat = 0;
    } else if (!strcmp(line, "QSTAT")) {
        char reply[176];
        pt_format(reply, sizeof reply, "QSTAT data_min=%u print_min=%u control_peak=%u console_peak=%u sensor_peak=%u storage_peak=%u isr_drop=%lu sample_drop=%lu wait_max_us=%lu\r\n",
                 (unsigned)QF_getPoolMin(1), (unsigned)QF_getPoolMin(2),
                 pt_rtos_queue_peak(0), pt_rtos_queue_peak(1), pt_rtos_queue_peak(2), pt_rtos_queue_peak(3),
                 (unsigned long)isr_refused, (unsigned long)sensor_refused, (unsigned long)me->sensor_wait_max);
        report(me, reply);
    } else if (!strncmp(line, "STRESS=", 7)) {
        unsigned value = line[7] >= '2' && line[7] <= '9' && line[8] == '\0' ? (unsigned)(line[7] - '0') : 0U;
        if (!strcmp(line + 7, "10")) {
            value = 10U;
        }
        if (!value) {
            report(me, "ERR command\r\n");
            return;
        }
        DataEvt *period = Q_NEW_X(DataEvt, 1, SENSOR_PERIOD);
        if (period) {
            period->data.adc = (uint16_t)value;
        }
        bool queued = period && QACTIVE_POST_X(&sensor.super, &period->super, 1, me);
        report(me, queued ? "OK STRESS\r\n" : "ERR busy\r\n");
    } else {
        report(me, "ERR command\r\n");
    }
}

static void statistics(Controller *me, uint32_t now, uint32_t time)
{
    static const char *const names[] = {"tap", "cue", "adc", "imu", "cmd", "store", "tx", "loop"};
    char line[176];
    if ((int32_t)(now - me->beat) >= 0) {
        uint32_t window = time - me->load_at;
        unsigned busy = window ? (unsigned)((uint64_t)me->work * 1000U / window) : 0U;
        pt_format(line, sizeof line, "HEART t_ms=%lu records=%u imu=%u tap_miss=%lu cue_miss=%lu adc_miss=%lu imu_miss=%lu busy_pm=%u ore=%lu rx_drop=%lu out_drop=%lu\r\n",
                 (unsigned long)now, me->recent_count, (unsigned)me->health.available,
                 (unsigned long)me->tap_period.missed, (unsigned long)me->cue_period.missed,
                 (unsigned long)me->adc_period.missed, (unsigned long)sensor_refused, busy,
                 (unsigned long)pt_serial_overrun(), (unsigned long)(pt_serial_dropped() + console_refused),
                 (unsigned long)me->dropped);
        report(me, line);
        me->load_at = time;
        me->work = 0;
        me->beat += 5000;
    }
    if (me->stat < Q_DIM(names)) {
        Counter *value = &me->counters[me->stat];
        uint32_t average = value->count ? (uint32_t)(value->total / value->count) : 0U;
        pt_format(line, sizeof line, "STAT name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n",
                 names[me->stat], (unsigned long)value->count, (unsigned long)value->minimum,
                 (unsigned long)average, (unsigned long)value->maximum);
    } else if (me->stat == Q_DIM(names)) {
        pt_format(line, sizeof line, "MEM msp_peak=%lu boot_adc_ms=%lu boot_imu_ms=%lu\r\n",
                 (unsigned long)pt_stack_used(), (unsigned long)me->adc_at, (unsigned long)me->imu_at);
    } else if (me->stat == Q_DIM(names) + 1U) {
        pt_format(line, sizeof line, "JITTER tap=%ld,%ld cue=%ld,%ld adc=%ld,%ld imu=%ld,%ld\r\n",
                 (long)me->tap_period.low, (long)me->tap_period.high, (long)me->cue_period.low,
                 (long)me->cue_period.high, (long)me->adc_period.low, (long)me->adc_period.high,
                 (long)me->imu_jitter_low, (long)me->imu_jitter_high);
    } else {
        return;
    }
    if (log_line(line)) {
        ++me->stat;
    }
}

static void control_tick(Controller *me)
{
    uint32_t now = HAL_GetTick();
    ports_ready = true;
    uint32_t begin = pt_now_us();
    uint32_t action = begin;
    if (release(&me->tap_period, now, action, PT_TAP_PERIOD_MS)) {
        sample_button(me, now);
        counter_add(&me->counters[0], pt_now_us() - action);
    }
    action = pt_now_us();
    if (release(&me->cue_period, now, action, 1)) {
        sample_cue(me, now);
        counter_add(&me->counters[1], pt_now_us() - action);
    }
    action = pt_now_us();
    if (release(&me->adc_period, now, action, PT_ADC_PERIOD_MS) && !me->adc_pending) {
        GPIOA->BSRR = GPIO_PIN_1;
        ADC1->CR |= ADC_CR_ADSTART;
        me->adc_pending = true;
        me->adc_deadline = now + 2U;
    }
    if (me->adc_pending && (ADC1->ISR & ADC_ISR_EOC)) {
        pt_tempo_sample(&me->tempo, (uint16_t)ADC1->DR);
        GPIOA->BSRR = GPIO_PIN_1 << 16;
        me->adc_pending = false;
        if (!me->adc_at) {
            me->adc_at = now;
        }
        counter_add(&me->counters[2], pt_now_us() - action);
    } else if (me->adc_pending && (int32_t)(now - me->adc_deadline) >= 0) {
        ADC1->CR |= ADC_CR_ADSTP;
        GPIOA->BSRR = GPIO_PIN_1 << 16;
        me->adc_pending = false;
    }
    if (me->round.phase == PT_SCORE) {
        score_step(me);
    }
    history_step(me);
    statistics(me, now, pt_now_us());
    uint32_t duration = pt_now_us() - begin;
    counter_add(&me->counters[7], duration);
    me->work += duration;
}

static QState control_common(Controller *me, const QEvt *event);
static QState control_active(Controller *me, const QEvt *event);

#define CONTROL_STATE(handler, parent) \
    static QState handler(Controller *me, const QEvt *event) { \
        (void)event; \
        return Q_SUPER(&parent); \
    }
CONTROL_STATE(control_idle, control_common)
CONTROL_STATE(control_count_in, control_active)
CONTROL_STATE(control_play, control_active)
CONTROL_STATE(control_score, control_active)
#undef CONTROL_STATE

static QState control_active(Controller *me, const QEvt *event)
{
    (void)event;
    return Q_SUPER(&control_common);
}

static QState control_common(Controller *me, const QEvt *event)
{
    PtPhase before = me->round.phase;
    switch (event->sig) {
    case CONTROL_TICK:
        /* Keep at most one controller wakeup queued during a delayed RTC step. */
        QTimeEvt_armX(&me->timer, 1U, 0U);
        control_tick(me);
        break;
    case SAMPLE:
        accept_sample(me, (const DataEvt *)event);
        break;
    case COMMAND: {
        uint32_t begin = pt_now_us();
        command(me, (const DataEvt *)event);
        counter_add(&me->counters[4], pt_now_us() - begin);
        break;
    }
    case SAVED:
        accept_saved(me, (const DataEvt *)event);
        break;
    default:
        return Q_SUPER(&QHsm_top);
    }
    if (before == me->round.phase) {
        return Q_HANDLED();
    }
    switch (me->round.phase) {
    case PT_COUNT_IN: return Q_TRAN(&control_count_in);
    case PT_PLAY: return Q_TRAN(&control_play);
    case PT_SCORE: return Q_TRAN(&control_score);
    default: return Q_TRAN(&control_idle);
    }
}

static QState control_init(Controller *me, const QEvt *event)
{
    (void)event;
    QTimeEvt_armX(&me->timer, 1U, 0U);
    return Q_TRAN(&control_idle);
}

static void sensor_report(Sensor *me, PtIo status)
{
#if PT_QP_COMPARE_MUTEX
    comparison_give();
#endif
    PtAccel result = {0};
    if (status == PT_IO_OK) {
        result = (PtAccel){pt_accel_mg(me->transfer.data[0], me->transfer.data[1]),
                           pt_accel_mg(me->transfer.data[2], me->transfer.data[3]),
                           pt_accel_mg(me->transfer.data[4], me->transfer.data[5])};
        me->failures = 0;
    } else if (++me->failures == 3U) {
        me->failures = 0;
        me->init_step = 0;
    }
    GPIOB->BSRR = GPIO_PIN_1 << 16;
    DataEvt *message = Q_NEW_X(DataEvt, 1, SAMPLE);
    if (!message) {
        ++sensor_refused;
        return;
    }
    message->data.sample.at = me->timestamp;
    message->data.sample.us = pt_now_us() - me->time_us;
    message->data.sample.value = result;
    message->data.sample.status = status;
    message->data.sample.low = me->release.low;
    message->data.sample.high = me->release.high;
    message->data.sample.wait = me->wait_us;
    if (!QACTIVE_POST_X(&controller.super, &message->super, 2, me)) {
        ++sensor_refused;
    }
}

static void sensor_start_transfer(Sensor *me)
{
    static const uint8_t registers[] = {0x75, 0x6b, 0x1c, 0x3b};
    static const uint8_t length[] = {1, 0, 0, 6};
    pt_i2c_transfer_start(&me->transfer, registers[me->init_step], length[me->init_step],
                          me->init_step == 1U ? 1U : 0U);
    QTimeEvt_armX(&me->transfer_tick, 1U, 0U);
}

static QState sensor_common(Sensor *me, const QEvt *event)
{
    if (event->sig == SENSOR_PERIOD) {
        me->period = (uint8_t)((const DataEvt *)event)->data.adc;
        (void)QTimeEvt_disarm(&me->timer);
        uint32_t ticks = period_ticks(me->period);
        QTimeEvt_armX(&me->timer, ticks, ticks);
        me->release.next = HAL_GetTick() + me->period;
        me->release.last = 0;
        return Q_HANDLED();
    }
    return Q_SUPER(&QHsm_top);
}

static QState sensor_ready(Sensor *me, const QEvt *event);
static QState sensor_busy(Sensor *me, const QEvt *event)
{
    if (event->sig == I2C_STEP) {
        bool done = false;
        /* Return to the scheduler between groups of at most four bus operations. */
        for (unsigned operations = 0; operations < 4U && !done; ++operations) {
            done = pt_i2c_transfer_step(&me->transfer);
        }
        if (!done) {
            QTimeEvt_armX(&me->transfer_tick, 1U, 0U);
            return Q_HANDLED();
        }
        PtIo status = me->transfer.status;
        if (status == PT_IO_OK && me->init_step == 0U && me->transfer.data[0] != 0x68) {
            status = PT_IO_BAD_ID;
        }
        if (status == PT_IO_OK && me->init_step < 3U) {
            ++me->init_step;
            sensor_start_transfer(me);
            return Q_HANDLED();
        }
        sensor_report(me, status);
        return Q_TRAN(&sensor_ready);
    }
    if (event->sig == SENSOR_TICK) {
        ++sensor_refused;
        return Q_HANDLED();
    }
    return Q_SUPER(&sensor_common);
}

static QState sensor_ready(Sensor *me, const QEvt *event)
{
    if (event->sig == SENSOR_TICK) {
        me->timestamp = HAL_GetTick();
        me->time_us = pt_now_us();
        (void)release(&me->release, me->timestamp, me->time_us, me->period);
        uint32_t requested = pt_now_us();
#if PT_QP_COMPARE_MUTEX
        comparison_take();
#endif
        me->wait_us = pt_now_us() - requested;
        GPIOB->BSRR = GPIO_PIN_1;
        sensor_start_transfer(me);
        return Q_TRAN(&sensor_busy);
    }
    return Q_SUPER(&sensor_common);
}

static QState sensor_init(Sensor *me, const QEvt *event)
{
    (void)event;
    me->period = PT_IMU_PERIOD_MS;
    me->release.next = HAL_GetTick() + me->period;
    QTimeEvt_armX(&me->timer, period_ticks(me->period), period_ticks(me->period));
    return Q_TRAN(&sensor_ready);
}

static void storage_result(Storage *me, bool ok)
{
#if PT_QP_COMPARE_MUTEX
    comparison_give();
#endif
    GPIOB->BSRR = GPIO_PIN_2 << 16;
    DataEvt *reply = Q_NEW(DataEvt, SAVED);
    reply->data.saved.id = me->write.id;
    reply->data.saved.us = pt_now_us() - me->started;
    reply->data.saved.flash = pt_flash_result();
    reply->data.saved.ok = ok;
    QACTIVE_POST(&controller.super, &reply->super, me);
}

static QState storage_ready(Storage *me, const QEvt *event);
static QState storage_writing(Storage *me, const QEvt *event)
{
    if (event->sig == FLASH_POLL) {
        if (!pt_flash_poll()) {
            if ((int32_t)(HAL_GetTick() - me->deadline) >= 0) {
                storage_result(me, false);
                return Q_TRAN(&storage_ready);
            }
            QTimeEvt_armX(&me->timer, 1, 0);
            return Q_HANDLED();
        }
        if (pt_flash_result().status != HAL_OK) {
            storage_result(me, false);
            return Q_TRAN(&storage_ready);
        }
        if (me->write.stage == PT_JOURNAL_ERASE) {
            me->write.stage = PT_JOURNAL_PROGRAM;
        } else if (++me->write.index == Q_DIM(me->write.words)) {
            me->write.stage = PT_JOURNAL_VERIFY;
        }
        QACTIVE_POST(&me->super, &flash_step, me);
        return Q_HANDLED();
    }
    if (event->sig != FLASH_STEP) {
        return Q_SUPER(&QHsm_top);
    }
    if (me->write.stage == PT_JOURNAL_SCAN) {
        if (pt_journal_find_slot(&me->journal, &me->flash, &me->write)) {
            QACTIVE_POST(&me->super, &flash_step, me);
            return Q_HANDLED();
        }
        storage_result(me, false);
        return Q_TRAN(&storage_ready);
    }
    if (me->write.stage == PT_JOURNAL_VERIFY) {
        storage_result(me, pt_journal_commit(&me->journal, &me->flash, &me->write));
        return Q_TRAN(&storage_ready);
    }
    bool erase = me->write.stage == PT_JOURNAL_ERASE;
    uint32_t address = me->write.offset + me->write.index * sizeof(uint64_t);
    if (!pt_flash_begin(address, erase, me->write.words[me->write.index])) {
        storage_result(me, false);
        return Q_TRAN(&storage_ready);
    }
    me->deadline = HAL_GetTick() + (erase ? 100U : 10U);
    QTimeEvt_armX(&me->timer, 1, 0);
    return Q_HANDLED();
}

static QState storage_ready(Storage *me, const QEvt *event)
{
    if (event->sig == SAVE) {
#if PT_QP_COMPARE_MUTEX
        comparison_take();
#endif
        const PtAttempt *attempt = &((const DataEvt *)event)->data.attempt;
        me->started = pt_now_us();
        GPIOB->BSRR = GPIO_PIN_2;
        if (!pt_journal_prepare(&me->journal, attempt, &me->write)) {
            me->write.id = attempt->id;
            storage_result(me, false);
            return Q_HANDLED();
        }
        QACTIVE_POST(&me->super, &flash_step, me);
        return Q_TRAN(&storage_writing);
    }
    return Q_SUPER(&QHsm_top);
}

static QState storage_init(Storage *me, const QEvt *event)
{
    (void)event;
    return Q_TRAN(&storage_ready);
}

static void console_rx(Console *me)
{
    PtSerialByte input;
    for (unsigned i = 0; i < 24U && pt_serial_receive(&input); ++i) {
        if (input.byte == '\r' || input.byte == '\n') {
            if (me->invalid) {
                pt_serial_submit("ERR input\r\n");
            } else if (me->length) {
                me->command[me->length] = '\0';
                if (!strcmp(me->command, "TASKS") || !strcmp(me->command, "STACK")) {
                    if (!me->metric_pending) {
                        me->metric_next = 0;
                        me->metric_stack = me->command[0] == 'S';
                        me->metric_pending = true;
                    }
                } else {
                    DataEvt *message = Q_NEW_X(DataEvt, 2, COMMAND);
                    if (!message) {
                        ++console_refused;
                    } else {
                        message->data.command.at = input.arrival_us;
                        memcpy(message->data.command.text, me->command, me->length + 1U);
                        if (!QACTIVE_POST_X(&controller.super, &message->super, 2, me)) {
                            ++console_refused;
                        }
                    }
                }
            }
            me->invalid = false;
            me->length = 0;
        } else if (me->length < sizeof me->command - 1U) {
            me->command[me->length++] = (char)input.byte;
        } else {
            me->invalid = true;
        }
    }
}

static QState console_ready(Console *me, const QEvt *event);
static QState console_writing(Console *me, const QEvt *event)
{
    switch (event->sig) {
    case CONSOLE_TICK:
        QTimeEvt_armX(&me->timer, 1U, 0U);
        console_rx(me);
        if (pt_serial_submit(me->pending->text)) {
            Q_DELETE_REF(me->pending);
            (void)QActive_recall(&me->super, &me->deferred);
            return Q_TRAN(&console_ready);
        }
        return Q_HANDLED();
    case RX_READY:
        console_rx(me);
        return Q_HANDLED();
    case PRINT:
        configASSERT(QActive_defer(&me->super, &me->deferred, event));
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

static QState console_ready(Console *me, const QEvt *event)
{
    switch (event->sig) {
    case CONSOLE_TICK:
        QTimeEvt_armX(&me->timer, 1U, 0U);
        console_rx(me);
        if (me->metric_pending) {
            kernel_metric_step(me);
        }
        (void)QActive_recall(&me->super, &me->deferred);
        return Q_HANDLED();
    case RX_READY:
        console_rx(me);
        return Q_HANDLED();
    case PRINT:
        if (pt_serial_submit(((const PrintEvt *)event)->text)) {
            (void)QActive_recall(&me->super, &me->deferred);
            return Q_HANDLED();
        }
        me->pending = (const PrintEvt *)QF_newRef_(event, (const QEvt *)me->pending);
        return Q_TRAN(&console_writing);
    default:
        return Q_SUPER(&QHsm_top);
    }
}

static QState console_init(Console *me, const QEvt *event)
{
    (void)event;
    QEQueue_init(&me->deferred, me->backlog, Q_DIM(me->backlog));
    QTimeEvt_armX(&me->timer, 1U, 0U);
    return Q_TRAN(&console_ready);
}

void pt_qp_uart_rx(void)
{
    if (!ports_ready) {
        return;
    }
    BaseType_t woken = pdFALSE;
    if (!QACTIVE_POST_X_FROM_ISR(&console.super, &rx_ready, 2, &woken, NULL)) {
        ++isr_refused;
    }
    portYIELD_FROM_ISR(woken);
}

void QF_onStartup(void)
{
}

void QF_onCleanup(void)
{
}

Q_NORETURN Q_onError(const char *module, int_t id)
{
    char reason[24];
    pt_format(reason, sizeof reason, "QP %d", (int)id);
    pt_rtos_fault(reason, module);
    for (;;) {
    }
}

#ifdef PT_QP_FAULT_TRACE
__attribute__((used, noreturn)) void pt_qp_hardfault(const uint32_t *frame)
{
    uintptr_t address = (uintptr_t)frame;
    if (address >= SRAM_BASE && address <= SRAM_BASE + 12U * 1024U - 8U * sizeof(uint32_t)) {
        char reason[54];
        pt_format(reason, sizeof reason, "hardfault pc=%lx lr=%lx psr=%lx",
                  (unsigned long)frame[6], (unsigned long)frame[5], (unsigned long)frame[7]);
        pt_rtos_fault(reason, "QP");
    }
    pt_rtos_fault("hardfault frame", "QP");
    for (;;) {
    }
}
#endif

void pt_lab3_run(ADC_HandleTypeDef *adc, I2C_HandleTypeDef *i2c, UART_HandleTypeDef *uart)
{
    (void)adc;
    pt_clock_start();
    pt_serial_start(uart);
    (void)pt_i2c_gpio_bind(i2c);
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    storage.flash = pt_flash_bind();
    bool ready = pt_journal_load(&storage.journal, &storage.flash);
    controller.next_attempt = storage.journal.newest + 1U;
    controller.recent_count = storage.journal.count;
    memcpy(controller.recent, storage.journal.attempts, sizeof controller.recent);
    uint32_t start = HAL_GetTick();
    controller.beat = start + 5000;
    controller.load_at = pt_now_us();
    controller.tap_period.next = start + 2;
    controller.cue_period.next = start + 1;
    controller.adc_period.next = start + 1;
    controller.stat = 10;
    QF_init();
#if PT_QP_COMPARE_MUTEX
    comparison_lock = xSemaphoreCreateMutexStatic(&comparison_lock_memory);
    configASSERT(comparison_lock);
#endif
    QF_poolInit(data_pool, sizeof data_pool, sizeof(DataEvt));
    QF_poolInit(print_pool, sizeof print_pool, sizeof(PrintEvt));
    QActive_ctor(&controller.super, Q_STATE_CAST(&control_init));
    QActive_ctor(&sensor.super, Q_STATE_CAST(&sensor_init));
    QActive_ctor(&storage.super, Q_STATE_CAST(&storage_init));
    QActive_ctor(&console.super, Q_STATE_CAST(&console_init));
    QTimeEvt_ctorX(&controller.timer, &controller.super, CONTROL_TICK, 0);
    QTimeEvt_ctorX(&sensor.timer, &sensor.super, SENSOR_TICK, 0);
    QTimeEvt_ctorX(&sensor.transfer_tick, &sensor.super, I2C_STEP, 0);
    QTimeEvt_ctorX(&storage.timer, &storage.super, FLASH_POLL, 0);
    QTimeEvt_ctorX(&console.timer, &console.super, CONSOLE_TICK, 0);
    QActive_setAttr(&controller.super, TASK_NAME_ATTR, "Control");
    QActive_setAttr(&console.super, TASK_NAME_ATTR, "Console");
    QActive_setAttr(&sensor.super, TASK_NAME_ATTR, "Sensor");
    QActive_setAttr(&storage.super, TASK_NAME_ATTR, "Storage");
    QActive_start(&controller.super, 5, control_queue, Q_DIM(control_queue), control_stack, sizeof control_stack, NULL);
    QActive_start(&console.super, 4, console_queue, Q_DIM(console_queue), console_stack, sizeof console_stack, NULL);
    QActive_start(&sensor.super, 3, sensor_queue, Q_DIM(sensor_queue), sensor_stack, sizeof sensor_stack, NULL);
    QActive_start(&storage.super, 2, storage_queue, Q_DIM(storage_queue), storage_stack, sizeof storage_stack, NULL);
    pt_rtos_queue_monitor(0, controller.super.eQueue);
    pt_rtos_queue_monitor(1, console.super.eQueue);
    pt_rtos_queue_monitor(2, sensor.super.eQueue);
    pt_rtos_queue_monitor(3, storage.super.eQueue);

    char boot[104];
    pt_format(boot, sizeof boot, "BOOT fw=pt-lab5 board=C031C6 storage=%u records=%u t_ms=%lu\r\n",
             (unsigned)ready, controller.recent_count, (unsigned long)start);
    log_line(boot);
    QF_run();
    pt_rtos_fault("scheduler", "QP");
}
