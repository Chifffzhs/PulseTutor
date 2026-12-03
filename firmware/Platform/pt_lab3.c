#include "pt_lab3.h"

#include <stdio.h>
#include <string.h>

#include "pt_board3.h"
#include "pt_i2c_gpio.h"

#if PT_RUNTIME == 4
#include "pt_freertos.h"
#include "queue.h"
#endif
#if PT_RUNTIME == 5
#include "pt_qp_smoke.h"
#endif

typedef enum { TAP_TASK, CUE_TASK, ADC_TASK, IMU_TASK, CMD_TASK, STORE_TASK, TX_TASK, LOOP_TASK, TASK_COUNT } Task;

typedef struct {
    uint32_t minimum;
    uint32_t maximum;
    uint32_t number;
    uint64_t total;
} TimeStats;

typedef struct {
    uint32_t next_ms;
    uint32_t previous_us;
    uint32_t misses;
    int32_t jitter_min;
    int32_t jitter_max;
    bool started;
} Release;

typedef enum { HISTORY_IDLE, HISTORY_BEGIN, HISTORY_ROWS, HISTORY_END, HISTORY_EMPTY } HistoryState;

typedef struct {
    PtAttempt attempts[PT_RECENT_ATTEMPTS];
    HistoryState state;
    uint8_t pending;
    uint8_t slot;
} History;

typedef struct {
    ADC_HandleTypeDef *adc;
    PtImuBus imu;
    PtFlash flash;
    PtRound round;
    PtJournal journal;
    PtTapFilter tap;
    PtTempoFilter tempo;
    PtAccelFilter motion;
    PtImuHealth health;
    History history;
    TimeStats time[TASK_COUNT];
    Release press_release;
    Release cue_release;
    Release adc_release;
    Release imu_release;
    uint32_t boot_imu_ms;
    uint32_t boot_adc_ms;
    uint32_t next_id;
    uint32_t output_errors;
    uint32_t input_losses;
    uint32_t heartbeat;
    uint32_t load_window_us;
    uint32_t work_us;
    volatile uint8_t imu_period_ms;
    uint8_t result_slot;
    uint8_t stat_index;
    uint8_t command_size;
    bool imu_bound;
    bool storage_ready;
    bool result_written;
    bool command_invalid;
    char command[32];
} PulseTutor;

static PulseTutor app;

typedef struct {
    PtAccel reading;
    PtIo status;
    uint32_t started_ms;
    uint32_t duration_us;
} ImuReading;

#if PT_RUNTIME == 4
enum { INPUT_STACK = 384, SENSOR_STACK = 144, STORE_STACK = 240, SENSOR_QUEUE_DEPTH = 4 };
static StaticTask_t input_tcb, sensor_tcb, storage_tcb;
static StackType_t input_stack[INPUT_STACK], sensor_stack[SENSOR_STACK], storage_stack[STORE_STACK];
static StaticQueue_t sensor_queue_storage;
static uint8_t sensor_queue_values[SENSOR_QUEUE_DEPTH * sizeof(ImuReading)];
static QueueHandle_t sensor_queue;
static TaskHandle_t storage_task;
static struct {
    PtJournal journal;
    PtAttempt attempt;
    uint32_t duration_us;
    bool written;
    volatile bool done;
} storage;
#endif

static void record(TimeStats *stats, uint32_t duration)
{
    if (stats->number == 0U || duration < stats->minimum) {
        stats->minimum = duration;
    }
    if (duration > stats->maximum) {
        stats->maximum = duration;
    }
    ++stats->number;
    stats->total += duration;
}

static void end_task(Task name, uint32_t started)
{
    uint32_t duration = pt_now_us() - started;
    record(&app.time[name], duration);
    app.work_us += duration;
}

static bool take_release(Release *release, uint32_t now_ms, uint32_t now_us, uint32_t period_ms)
{
    int32_t late = (int32_t)(now_ms - release->next_ms);
    if (late < 0) {
        return false;
    }
    uint32_t missed = (uint32_t)late / period_ms;
    release->misses += missed;
    release->next_ms += (missed + 1U) * period_ms;
    if (release->started) {
        int32_t jitter = (int32_t)(now_us - release->previous_us) - (int32_t)(period_ms * 1000U);
        if (jitter < release->jitter_min) {
            release->jitter_min = jitter;
        }
        if (jitter > release->jitter_max) {
            release->jitter_max = jitter;
        }
    }
    release->started = true;
    release->previous_us = now_us;
    return true;
}

static void publish(const char *line)
{
    if (!pt_serial_submit(line)) {
        ++app.output_errors;
    }
}

static bool read_adc(uint16_t *code)
{
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_SET);
    bool valid = HAL_ADC_Start(app.adc) == HAL_OK;
    if (valid) {
        valid = HAL_ADC_PollForConversion(app.adc, 2U) == HAL_OK;
        if (valid) {
            *code = (uint16_t)HAL_ADC_GetValue(app.adc);
        }
        (void)HAL_ADC_Stop(app.adc);
    }
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_RESET);
    return valid;
}

static void tap_step(uint32_t now)
{
    uint32_t original;
    bool pin = HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == GPIO_PIN_SET;
    if (pt_tap_sample(&app.tap, pin, now, &original)) {
        HAL_GPIO_TogglePin(GPIOA, GPIO_PIN_4);
        pt_round_tap(&app.round, original);
        char line[72];
        snprintf(line, sizeof line, "TAP edge=%lu accepted=%lu\r\n",
                 (unsigned long)original, (unsigned long)now);
        publish(line);
    }
}

static void cue_step(uint32_t now)
{
    PtRoundTick tick = pt_round_tick(&app.round, now);
    if (tick.led_changed) {
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, app.round.led ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
    if (tick.cue_changed) {
        char line[96];
        snprintf(line, sizeof line, "CUE id=%lu beat=%u due_ms=%lu at_ms=%lu edge=%u\r\n",
                 (unsigned long)app.round.attempt.id, (unsigned)tick.next_cue,
                 (unsigned long)tick.planned_ms, (unsigned long)now, (unsigned)tick.led_changed);
        publish(line);
    }
}

static ImuReading read_imu(uint32_t now)
{
    static uint8_t failed_reads;
    uint32_t started = pt_now_us();
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_SET);
    ImuReading result = {.status = PT_IO_OK, .started_ms = now};
    if (!app.imu_bound) {
        uint8_t id = 0;
        result.status = pt_imu_open(&app.imu, &id);
        app.imu_bound = result.status == PT_IO_OK;
    }
    if (app.imu_bound) {
        result.status = pt_imu_read(&app.imu, &result.reading);
    }
    if (result.status == PT_IO_OK) {
        failed_reads = 0;
    } else if (++failed_reads >= 3U) {
        app.imu_bound = false;
        failed_reads = 0;
    }

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_RESET);
    result.duration_us = pt_now_us() - started;
    return result;
}

static void use_imu(const ImuReading *sample)
{
    PtIo status = sample->status;
    if (status == PT_IO_OK) {
        if (app.boot_imu_ms == 0) {
            app.boot_imu_ms = HAL_GetTick();
        }
        uint8_t motion_before = app.round.motion_mask;
        pt_round_accel(&app.round, pt_accel_sample(&app.motion, sample->reading), sample->started_ms);
        if (app.round.motion_mask != motion_before) {
            char line[78];
            snprintf(line, sizeof line, "MOTION id=%lu mask=%u t_ms=%lu\r\n",
                     (unsigned long)app.round.attempt.id, (unsigned)app.round.motion_mask,
                     (unsigned long)HAL_GetTick());
            publish(line);
        }
    } else if (app.health.error_run >= 2U) {
        app.motion = (PtAccelFilter){0};
    }
    if (pt_imu_health(&app.health, status)) {
        char line[88];
        snprintf(line, sizeof line, "IMU t_ms=%lu available=%u cause=%s\r\n",
                 (unsigned long)sample->started_ms, (unsigned)app.health.available, pt_io_name(status));
        publish(line);
        if (!app.health.available && app.round.phase != PT_IDLE && app.round.phase != PT_SCORE) {
            pt_round_abort(&app.round);
            HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_RESET);
            publish("ABORT sensor\r\n");
        }
    }
}

static bool submit_attempt_row(const char *prefix, const PtAttempt *attempt, uint8_t slot)
{
    PtHit kind = (PtHit)attempt->hit[slot];
    char offset[8] = "";
    if (kind == PT_ON || kind == PT_EARLY || kind == PT_LATE) {
        snprintf(offset, sizeof offset, "%d", attempt->offset_ms[slot]);
    }
    char line[84];
    snprintf(line, sizeof line, "%s%lu,%u,%s,%s,%u,%u\r\n", prefix,
             (unsigned long)attempt->id, (unsigned)slot + 1U, offset, pt_hit_name(kind),
             (unsigned)attempt->bpm, kind == PT_MOTION);
    return pt_serial_submit(line);
}

static void finish_score(void)
{
    uint8_t bins[PT_MOTION + 1] = {0};
    uint32_t sum = 0;
    PtAttempt *attempt = &app.round.attempt;
    for (unsigned i = 0; i < PT_SLOTS; ++i) {
        PtHit kind = (PtHit)attempt->hit[i];
        ++bins[kind];
        if (kind == PT_ON || kind == PT_EARLY || kind == PT_LATE) {
            int16_t offset = attempt->offset_ms[i];
            sum += (uint32_t)(offset < 0 ? -offset : offset);
        }
    }
    unsigned eligible = bins[PT_ON] + bins[PT_EARLY] + bins[PT_LATE];
    char mean[16] = "";
    if (eligible) {
        uint32_t centi_ms = (sum * 100U + eligible / 2U) / eligible;
        snprintf(mean, sizeof mean, "%lu.%02lu", (unsigned long)(centi_ms / 100U),
                 (unsigned long)(centi_ms % 100U));
    }

    char line[132];
    snprintf(line, sizeof line, "SUMMARY id=%lu on=%u early=%u late=%u miss=%u motion=%u extra=%u mae_ms=%s saved=%u\r\n",
             (unsigned long)attempt->id, bins[PT_ON], bins[PT_EARLY], bins[PT_LATE],
             bins[PT_MISS], bins[PT_MOTION], (unsigned)attempt->extras, mean, (unsigned)app.result_written);
    if (pt_serial_submit(line)) {
        app.result_slot = 0;
        pt_round_abort(&app.round);
    }
}

static bool write_score(PtJournal *journal, const PtAttempt *attempt)
{
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_2, GPIO_PIN_SET);
    bool written = app.storage_ready && pt_journal_append(journal, &app.flash, attempt);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_2, GPIO_PIN_RESET);
    return written;
}

static void log_store(uint32_t duration)
{
    PtFlashResult flash = pt_flash_result();
    char line[120];
    snprintf(line, sizeof line, "STORE id=%lu ok=%u time_us=%lu offset=%lu op=%u status=%u flags=%lx\r\n",
             (unsigned long)app.round.attempt.id, (unsigned)app.result_written,
             (unsigned long)duration, (unsigned long)flash.offset,
             (unsigned)flash.operation, (unsigned)flash.status, (unsigned long)flash.error_flags);
    publish(line);
    record(&app.time[STORE_TASK], duration);
    app.work_us += duration;
    app.result_slot = 1U;
}

static void score_step(void)
{
#if PT_RUNTIME == 4
    static bool writing;
    if (app.result_slot == 0U) {
        if (!writing) {
            storage.journal = app.journal;
            storage.attempt = app.round.attempt;
            storage.done = false;
            writing = true;
            xTaskNotifyGive(storage_task);
            return;
        }
        if (!storage.done) {
            return;
        }
        __DMB();
        app.journal = storage.journal;
        app.result_written = storage.written;
        log_store(storage.duration_us);
        writing = false;
    }
#else
    if (app.result_slot == 0U) {
        uint32_t started = pt_now_us();
        app.result_written = write_score(&app.journal, &app.round.attempt);
        log_store(pt_now_us() - started);
    }
#endif
    if (app.result_slot <= PT_SLOTS) {
        if (submit_attempt_row("", &app.round.attempt, app.result_slot - 1U)) {
            ++app.result_slot;
        }
    } else {
        finish_score();
    }
}

static void history_step(void)
{
    if (app.history.state == HISTORY_IDLE) {
        return;
    }
    if (app.history.state == HISTORY_BEGIN) {
        if (pt_serial_submit("HISTORY BEGIN\r\n")) {
            app.history.state = HISTORY_ROWS;
        }
        return;
    }
    if (app.history.state != HISTORY_ROWS) {
        const char *terminator = app.history.state == HISTORY_END ? "HISTORY END\r\n" : "HISTORY EMPTY\r\n";
        if (pt_serial_submit(terminator)) {
            app.history.state = HISTORY_IDLE;
        }
        return;
    }
    PtAttempt *attempt = &app.history.attempts[app.history.pending - 1U];
    if (submit_attempt_row("HIST ", attempt, app.history.slot)) {
        if (++app.history.slot == PT_SLOTS) {
            app.history.slot = 0;
            if (--app.history.pending == 0U) {
                app.history.state = HISTORY_END;
            }
        }
    }
}

static void status_line(uint32_t arrival_us)
{
    char line[176];
    snprintf(line, sizeof line, "STATUS state=%s bpm=%u locked=%u imu=%u records=%u t_ms=%lu reply_us=%lu\r\n",
             pt_phase_name(app.round.phase), (unsigned)app.tempo.bpm,
             app.round.phase == PT_IDLE ? 0U : (unsigned)app.round.attempt.bpm,
             (unsigned)app.health.available, (unsigned)app.journal.count,
             (unsigned long)HAL_GetTick(), (unsigned long)(pt_now_us() - arrival_us));
    publish(line);
}

#if PT_RUNTIME == 4
static void kernel_status(bool memory);
#endif

static void dispatch(uint32_t arrival_us)
{
    if (strcmp(app.command, "STATUS") == 0) {
        status_line(arrival_us);
    } else if (strcmp(app.command, "START") == 0) {
        if (app.round.phase != PT_IDLE) {
            publish("ERR busy\r\n");
        } else if (!app.health.available || app.tempo.count < 5U) {
            publish("ERR inputs\r\n");
        } else if (pt_round_start(&app.round, app.next_id, app.tempo.bpm, HAL_GetTick())) {
            ++app.next_id;
            publish("OK START\r\n");
        } else {
            publish("ERR attempt_id\r\n");
        }
    } else if (strcmp(app.command, "ABORT") == 0) {
        if (app.round.phase == PT_COUNT_IN || app.round.phase == PT_PLAY) {
            pt_round_abort(&app.round);
            HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_RESET);
            publish("OK ABORT\r\n");
        } else {
            publish("ERR idle\r\n");
        }
    } else if (strcmp(app.command, "HISTORY") == 0) {
        if (app.history.state != HISTORY_IDLE) {
            publish("ERR history_busy\r\n");
        } else {
            memcpy(app.history.attempts, app.journal.attempts, sizeof app.history.attempts);
            app.history.pending = app.journal.count;
            app.history.slot = 0;
            app.history.state = app.history.pending ? HISTORY_BEGIN : HISTORY_EMPTY;
        }
    } else if (strcmp(app.command, "HELP") == 0) {
        publish("HELP STATUS START ABORT HISTORY STATS STRESS=2..10\r\n");
#if PT_RUNTIME == 4
    } else if (strcmp(app.command, "TASKS") == 0) {
        kernel_status(false);
    } else if (strcmp(app.command, "STACK") == 0) {
        kernel_status(true);
#endif
    } else if (strcmp(app.command, "STATS") == 0) {
        app.stat_index = 0;
    } else if (strncmp(app.command, "STRESS=", 7) == 0 && app.command[8] == '\0'
               && app.command[7] >= '2' && app.command[7] <= '9') {
        app.imu_period_ms = (uint8_t)(app.command[7] - '0');
#if PT_RUNTIME != 4
        app.imu_release.next_ms = HAL_GetTick() + app.imu_period_ms;
#endif
        publish("OK STRESS\r\n");
    } else if (strcmp(app.command, "STRESS=10") == 0) {
        app.imu_period_ms = PT_IMU_PERIOD_MS;
#if PT_RUNTIME != 4
        app.imu_release.next_ms = HAL_GetTick() + app.imu_period_ms;
#endif
        publish("OK STRESS\r\n");
    } else {
        publish("ERR command\r\n");
    }
}

static void command_step(void)
{
    uint32_t loss = pt_serial_overrun() + pt_serial_dropped();
    if (loss != app.input_losses) {
        app.command_invalid = true;
        app.input_losses = loss;
    }

    PtSerialByte input;
    if (!pt_serial_receive(&input)) {
        return;
    }
    uint32_t started = pt_now_us();
    if (input.byte == '\r' || input.byte == '\n') {
        if (app.command_invalid) {
            app.command_invalid = false;
            publish("ERR input\r\n");
        } else if (app.command_size) {
            app.command[app.command_size] = '\0';
            dispatch(input.arrival_us);
        }
        app.command_size = 0;
    } else if (input.byte >= 32U && input.byte <= 126U
               && app.command_size < sizeof app.command - 1U && !app.command_invalid) {
        app.command[app.command_size++] = (char)input.byte;
    } else {
        app.command_invalid = true;
    }
    end_task(CMD_TASK, started);
}

static void diagnostics(uint32_t now, uint32_t fine)
{
    static const char *const task_names[TASK_COUNT] = {"tap","cue","adc","imu","cmd","store","tx","loop"};
    char line[176];
    if ((int32_t)(now - app.heartbeat) >= 0) {
        uint32_t window = fine - app.load_window_us;
        unsigned permille = window ? (unsigned)((uint64_t)app.work_us * 1000U / window) : 0U;
        snprintf(line, sizeof line, "HEART t_ms=%lu records=%u imu=%u tap_miss=%lu cue_miss=%lu adc_miss=%lu imu_miss=%lu busy_pm=%u ore=%lu rx_drop=%lu out_drop=%lu\r\n",
                 (unsigned long)now, (unsigned)app.journal.count, (unsigned)app.health.available,
                 (unsigned long)app.press_release.misses, (unsigned long)app.cue_release.misses,
                 (unsigned long)app.adc_release.misses, (unsigned long)app.imu_release.misses,
                 permille, (unsigned long)pt_serial_overrun(), (unsigned long)pt_serial_dropped(),
                 (unsigned long)app.output_errors);
        publish(line);
        app.heartbeat += 5000U;
        app.work_us = 0;
        app.load_window_us = fine;
    }
    if (app.stat_index < TASK_COUNT) {
        const TimeStats *stats = &app.time[app.stat_index];
        uint32_t average = stats->number ? (uint32_t)(stats->total / stats->number) : 0U;
        snprintf(line, sizeof line, "STAT name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n",
                 task_names[app.stat_index], (unsigned long)stats->number,
                 (unsigned long)stats->minimum, (unsigned long)average, (unsigned long)stats->maximum);
        if (pt_serial_submit(line)) {
            ++app.stat_index;
        }
    } else if (app.stat_index == TASK_COUNT) {
        snprintf(line, sizeof line, "MEM msp_peak=%lu boot_adc_ms=%lu boot_imu_ms=%lu\r\n",
                 (unsigned long)pt_stack_used(), (unsigned long)app.boot_adc_ms,
                 (unsigned long)app.boot_imu_ms);
        if (pt_serial_submit(line)) {
            ++app.stat_index;
        }
    } else if (app.stat_index == TASK_COUNT + 1U) {
        snprintf(line, sizeof line, "JITTER tap=%ld,%ld cue=%ld,%ld adc=%ld,%ld imu=%ld,%ld\r\n",
                 (long)app.press_release.jitter_min, (long)app.press_release.jitter_max,
                 (long)app.cue_release.jitter_min, (long)app.cue_release.jitter_max,
                 (long)app.adc_release.jitter_min, (long)app.adc_release.jitter_max,
                 (long)app.imu_release.jitter_min, (long)app.imu_release.jitter_max);
        if (pt_serial_submit(line)) {
            ++app.stat_index;
        }
    }
}


#if PT_RUNTIME == 4
static void kernel_status(bool memory)
{
    TaskStatus_t tasks[5];
    uint32_t total = 0;
    UBaseType_t count = uxTaskGetSystemState(tasks, 5, &total);
    for (UBaseType_t i = 0; i < count; ++i) {
        char line[105];
        if (memory) {
            snprintf(line, sizeof line, "STACK task=%s free_words=%u\r\n",
                     tasks[i].pcTaskName, (unsigned)tasks[i].usStackHighWaterMark);
        } else {
            snprintf(line, sizeof line, "TASK name=%s prio=%u elapsed_us=%lu\r\n",
                     tasks[i].pcTaskName, (unsigned)tasks[i].uxCurrentPriority,
                     (unsigned long)tasks[i].ulRunTimeCounter);
        }
        publish(line);
    }
    char line[120];
    snprintf(line, sizeof line, "KERNEL t_us=%lu switches=%lu tick_hz=%u tick_max_us=%lu msp_peak=%lu\r\n",
             (unsigned long)total, (unsigned long)pt_rtos_switches(), (unsigned)PT_OS_HZ,
             (unsigned long)pt_rtos_hook_max_us(), (unsigned long)pt_stack_used());
    publish(line);
}
#endif

static void poll_inputs(void)
{
    uint32_t loop_start = pt_now_us();
    uint32_t now = HAL_GetTick();
    if (take_release(&app.press_release, now, loop_start, PT_TAP_PERIOD_MS)) {
        tap_step(now);
        end_task(TAP_TASK, loop_start);
    }
    uint32_t start = pt_now_us();
    now = HAL_GetTick();
    if (take_release(&app.cue_release, now, start, 1U)) {
        cue_step(now);
        end_task(CUE_TASK, start);
    }
    start = pt_now_us();
    now = HAL_GetTick();
    if (take_release(&app.adc_release, now, start, PT_ADC_PERIOD_MS)) {
        uint16_t code;
        if (read_adc(&code)) {
            pt_tempo_sample(&app.tempo, code);
            if (app.boot_adc_ms == 0) {
                app.boot_adc_ms = HAL_GetTick();
            }
        }
        end_task(ADC_TASK, start);
    }
#if PT_RUNTIME == 4
    ImuReading sample;
    if (xQueueReceive(sensor_queue, &sample, 0) == pdPASS) {
        use_imu(&sample);
        record(&app.time[IMU_TASK], sample.duration_us);
        app.work_us += sample.duration_us;
    }
    for (unsigned i = 0; i < 12; ++i) {
        command_step();
    }
#else
    start = pt_now_us();
    now = HAL_GetTick();
    if (take_release(&app.imu_release, now, start, app.imu_period_ms)) {
        ImuReading sample = read_imu(now);
        use_imu(&sample);
        end_task(IMU_TASK, start);
    }
    command_step();
#endif
    if (app.round.phase == PT_SCORE) {
        score_step();
    }
    history_step();
#if PT_RUNTIME != 4
    start = pt_now_us();
    if (pt_serial_transmit_step()) {
        end_task(TX_TASK, start);
    }
#endif
    diagnostics(HAL_GetTick(), pt_now_us());
    record(&app.time[LOOP_TASK], pt_now_us() - loop_start);
}

#if PT_RUNTIME == 4
static void controller_loop(void *context)
{
    (void)context;
    TickType_t phase = xTaskGetTickCount();
    for (;;) {
        poll_inputs();
        (void)xTaskDelayUntil(&phase, 1U);
    }
}

static void sensor_loop(void *context)
{
    (void)context;
    TickType_t phase = xTaskGetTickCount();
    for (;;) {
        uint32_t fine = pt_now_us();
        uint32_t now = HAL_GetTick();
        uint8_t period = app.imu_period_ms;
        if (take_release(&app.imu_release, now, fine, period)) {
            ImuReading sample = read_imu(now);
            if (xQueueSend(sensor_queue, &sample, 0) != pdPASS) {
                ++app.imu_release.misses;
            }
        }
        TickType_t ticks = pdMS_TO_TICKS(period);
        (void)xTaskDelayUntil(&phase, ticks ? ticks : 1U);
    }
}

static void storage_loop(void *context)
{
    (void)context;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t start = pt_now_us();
        storage.written = write_score(&storage.journal, &storage.attempt);
        storage.duration_us = pt_now_us() - start;
        __DMB();
        storage.done = true;
    }
}
#endif

void pt_lab3_run(ADC_HandleTypeDef *adc, I2C_HandleTypeDef *i2c, UART_HandleTypeDef *uart)
{
    pt_clock_start();
    pt_serial_start(uart);
#ifdef PT_EXPERIMENT
    pt_rtos_experiment();
#endif
#if PT_RUNTIME == 5
    pt_qp_smoke();
#endif
    app.adc = adc;
    app.imu = pt_i2c_gpio_bind(i2c);
    app.flash = pt_flash_bind();
    app.storage_ready = pt_journal_load(&app.journal, &app.flash);
    app.next_id = app.journal.newest + 1U;
    app.imu_period_ms = PT_IMU_PERIOD_MS;
    app.stat_index = TASK_COUNT + 2U;
    uint32_t start_ms = HAL_GetTick();
    app.press_release.next_ms = start_ms + 2U;
    app.cue_release.next_ms = start_ms + 1U;
    app.adc_release.next_ms = start_ms + 1U;
    app.imu_release.next_ms = start_ms + 6U;
    app.heartbeat = start_ms + 5000U;
    app.load_window_us = pt_now_us();

    char boot[104];
#if PT_RUNTIME == 4
    const char *version = "pt-lab4";
#else
    const char *version = "pt-lab3-r2";
#endif
    snprintf(boot, sizeof boot, "BOOT fw=%s board=C031C6 storage=%u records=%u t_ms=%lu\r\n",
             version, (unsigned)app.storage_ready, (unsigned)app.journal.count, (unsigned long)start_ms);
    publish(boot);

#if PT_RUNTIME == 4
    sensor_queue = xQueueCreateStatic(SENSOR_QUEUE_DEPTH, sizeof(ImuReading),
                                      sensor_queue_values, &sensor_queue_storage);
    configASSERT(sensor_queue);
    configASSERT(xTaskCreateStatic(controller_loop, "Input", INPUT_STACK, NULL, 5,
                                   input_stack, &input_tcb));
    configASSERT(xTaskCreateStatic(sensor_loop, "Sensor", SENSOR_STACK, NULL, 4,
                                   sensor_stack, &sensor_tcb));
    storage_task = xTaskCreateStatic(storage_loop, "Storage", STORE_STACK, NULL, 2,
                                     storage_stack, &storage_tcb);
    configASSERT(storage_task);
    vTaskStartScheduler();
    pt_kernel_assert();
#else
    for (;;) {
        poll_inputs();
    }
#endif
}
