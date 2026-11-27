#include "pt_lab2.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "pt_inputs.h"
#include "pt_i2c_gpio.h"

enum {
    MISSING_ADDRESS = 0x69U,
    IO_TIMEOUT_MS = 2,
    SUMMARY_PERIOD_MS = 250,
};

typedef struct {
    uint32_t next;
    uint32_t periods;
    uint32_t missed;
} Release;

typedef struct {
    UART_HandleTypeDef *uart;
    char output[256];
    size_t sent;
    size_t used;
    char command[24];
    size_t length;
    bool overflow;
    uint32_t dropped;
} Console;

static bool released(Release *release, uint32_t now, uint32_t period)
{
    if ((int32_t)(now - release->next) < 0) {
        return false;
    }
    uint32_t skipped = (now - release->next) / period;
    release->next += (skipped + 1U) * period;
    release->missed += skipped;
    ++release->periods;
    return true;
}

static bool read_adc(ADC_HandleTypeDef *adc, uint16_t *value)
{
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_SET);
    bool valid = HAL_ADC_Start(adc) == HAL_OK;
    if (valid) {
        valid = HAL_ADC_PollForConversion(adc, IO_TIMEOUT_MS) == HAL_OK;
        if (valid) {
            *value = (uint16_t)HAL_ADC_GetValue(adc);
        }
        (void)HAL_ADC_Stop(adc);
    }
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_RESET);
    return valid;
}

static void queue_line(Console *console, const char *line)
{
    size_t length = strlen(line);
    if (console->sent == console->used) {
        console->sent = 0;
        console->used = 0;
    } else if (length > sizeof console->output - console->used && console->sent != 0U) {
        size_t remaining = console->used - console->sent;
        memmove(console->output, console->output + console->sent, remaining);
        console->sent = 0;
        console->used = remaining;
    }
    if (length > sizeof console->output - console->used) {
        ++console->dropped;
        return;
    }
    memcpy(console->output + console->used, line, length);
    console->used += length;
}

static const char *poll_console(Console *console)
{
    USART_TypeDef *port = console->uart->Instance;
    if (console->sent < console->used && (port->ISR & USART_ISR_TXE_TXFNF)) {
        port->TDR = (uint8_t)console->output[console->sent++];
    }
    if (port->ISR & USART_ISR_ORE) {
        port->ICR = USART_ICR_ORECF;
        console->overflow = true;
    }
    if (!(port->ISR & USART_ISR_RXNE_RXFNE)) {
        return NULL;
    }
    char byte = (char)port->RDR;
    if (byte == '\r' || byte == '\n') {
        if (console->overflow) {
            console->length = 0;
            console->overflow = false;
            queue_line(console, "ERR input\r\n");
            return NULL;
        }
        if (console->length != 0U) {
            console->command[console->length] = '\0';
            console->length = 0;
            return console->command;
        }
    } else if (console->length < sizeof console->command - 1U && !console->overflow) {
        console->command[console->length++] = byte;
    } else {
        console->overflow = true;
    }
    return NULL;
}

void pt_lab2_run(ADC_HandleTypeDef *adc, I2C_HandleTypeDef *i2c, UART_HandleTypeDef *uart)
{
    const PtImuBus bus = pt_i2c_gpio_bind(i2c);
    Console console = {.uart = uart};
    PtTapFilter tap = {0};
    PtTempoFilter tempo = {0};
    PtAccelFilter motion = {0};
    PtImuHealth health = {0};
    PtAccel latest = {0};
    uint16_t adc_code = 0;
    uint8_t id = 0;
    char line[172];

    PtIo initialization = pt_imu_open(&bus, &id);
    bool imu_initialized = initialization == PT_IO_OK;
    PtIo last_imu = imu_initialized ? pt_imu_read(&bus, &latest) : initialization;
    bool adc_ok = read_adc(adc, &adc_code);
    snprintf(line, sizeof line, "SELF gpio=%u adc=%s code=%u imu=%s id=%02X data=%s xyz=%d,%d,%d\r\n",
             (unsigned)HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0), adc_ok ? "ok" : "error",
             (unsigned)adc_code, pt_io_name(initialization), (unsigned)id, pt_io_name(last_imu),
             latest.x, latest.y, latest.z);
    queue_line(&console, line);

    uint32_t now = HAL_GetTick();
    Release tap_release = {.next = now};
    Release adc_release = {.next = now + PT_ADC_PERIOD_MS};
    Release imu_release = {.next = now + PT_IMU_PERIOD_MS};
    /* Format telemetry between I2C releases. */
    Release summary_release = {.next = now + SUMMARY_PERIOD_MS + 4U};
    uint32_t last_tap = 0;
    uint32_t tap_count = 0;
    uint32_t adc_errors = !adc_ok;
    uint32_t imu_errors = 0;
    bool stream = true;
    if (adc_ok) {
        pt_tempo_sample(&tempo, adc_code);
    }

    for (;;) {
        now = HAL_GetTick();
        const char *command = poll_console(&console);
        if (released(&tap_release, now, PT_TAP_PERIOD_MS)) {
            bool pin = HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == GPIO_PIN_SET;
            if (pt_tap_sample(&tap, pin, now, &last_tap)) {
                ++tap_count;
                HAL_GPIO_TogglePin(GPIOA, GPIO_PIN_4);
                snprintf(line, sizeof line, "TAP edge=%lu accepted=%lu count=%lu\r\n",
                         (unsigned long)last_tap, (unsigned long)now, (unsigned long)tap_count);
                queue_line(&console, line);
            }
        }
        if (released(&adc_release, now, PT_ADC_PERIOD_MS)) {
            if (read_adc(adc, &adc_code)) {
                pt_tempo_sample(&tempo, adc_code);
            } else {
                ++adc_errors;
            }
        }
        if (released(&imu_release, now, PT_IMU_PERIOD_MS)) {
            PtAccel sample;
            if (!imu_initialized) {
                last_imu = pt_imu_open(&bus, &id);
                imu_initialized = last_imu == PT_IO_OK;
            }
            if (imu_initialized) {
                last_imu = pt_imu_read(&bus, &sample);
            }
            if (last_imu == PT_IO_OK) {
                latest = pt_accel_sample(&motion, sample);
            } else {
                ++imu_errors;
                if (health.error_run >= 2U) {
                    imu_initialized = false;
                    motion = (PtAccelFilter){0};
                }
            }
            if (pt_imu_health(&health, last_imu)) {
                snprintf(line, sizeof line, "IMU available=%u cause=%s t_ms=%lu\r\n",
                         (unsigned)health.available, pt_io_name(last_imu), (unsigned long)now);
                queue_line(&console, line);
            }
        }
        if (command != NULL) {
            if (strcmp(command, "NACK") == 0) {
                PtIo status = pt_i2c_gpio_probe(MISSING_ADDRESS);
                snprintf(line, sizeof line, "NACK addr=69 status=%s\r\n", pt_io_name(status));
                queue_line(&console, line);
            } else if (strcmp(command, "PROBE") == 0) {
                PtIo status = pt_imu_open(&bus, &id);
                snprintf(line, sizeof line, "PROBE addr=68 id=%02X status=%s\r\n",
                         (unsigned)id, pt_io_name(status));
                queue_line(&console, line);
            } else if (strcmp(command, "QUIET") == 0) {
                stream = false;
                queue_line(&console, "OK QUIET\r\n");
            } else if (strcmp(command, "SENSORS") == 0) {
                stream = true;
                queue_line(&console, "OK SENSORS\r\n");
            } else {
                queue_line(&console, "ERR command\r\n");
            }
        }
        if (released(&summary_release, now, SUMMARY_PERIOD_MS) && stream) {
            const PtAccel rest = {.z = 1000};
            snprintf(line, sizeof line,
                     "S t=%lu raw=%u med=%u bpm=%u xyz=%d,%d,%d move=%u imu=%s tap=%lu n=%lu,%lu,%lu miss=%lu,%lu,%lu err=%lu,%lu drop=%lu\r\n",
                     (unsigned long)now, (unsigned)adc_code, (unsigned)tempo.filtered,
                     (unsigned)tempo.bpm, latest.x, latest.y, latest.z,
                     (unsigned)(health.available && pt_accel_deviates(latest, rest)),
                     pt_io_name(last_imu), (unsigned long)tap_count, (unsigned long)tap_release.periods,
                     (unsigned long)adc_release.periods, (unsigned long)imu_release.periods,
                     (unsigned long)tap_release.missed, (unsigned long)adc_release.missed,
                     (unsigned long)imu_release.missed, (unsigned long)adc_errors,
                     (unsigned long)imu_errors, (unsigned long)console.dropped);
            queue_line(&console, line);
        }
    }
}
