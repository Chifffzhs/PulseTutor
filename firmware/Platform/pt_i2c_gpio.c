#include "pt_i2c_gpio.h"

#include <stdbool.h>
#include <stddef.h>

enum {
    SCL = 8U,
    SDA = 9U,
    IMU_ADDRESS = 0x68U,
    HALF_PERIOD_US = 5U,
    STRETCH_LIMIT_US = 100U
};

static uint32_t cycles_per_us;

static uint32_t elapsed_cycles(uint32_t since, uint32_t now)
{
    return since >= now ? since - now : since + SysTick->LOAD + 1U - now;
}

static void delay_us(uint32_t us)
{
    uint32_t start = SysTick->VAL;
    uint32_t interval = us * cycles_per_us;
    while (elapsed_cycles(start, SysTick->VAL) < interval) {
    }
}

static void release_line(unsigned pin)
{
    uint32_t shift = 2U * pin;
    GPIOB->MODER &= ~(3UL << shift);
}

static void pull_low(unsigned pin)
{
    uint32_t shift = 2U * pin;
    GPIOB->BSRR = 1UL << (16U + pin);
    GPIOB->MODER = (GPIOB->MODER & ~(3UL << shift)) | (1UL << shift);
}

static bool line_high(unsigned pin)
{
    return (GPIOB->IDR & (1UL << pin)) != 0U;
}

static PtIo clock_high(void)
{
    release_line(SCL);
#if PT_RUNTIME == 5
    delay_us(HALF_PERIOD_US);
    return line_high(SCL) ? PT_IO_OK : PT_IO_TIMEOUT;
#else
    uint32_t start = SysTick->VAL;
    uint32_t limit = STRETCH_LIMIT_US * cycles_per_us;
    while (!line_high(SCL)) {
        if (elapsed_cycles(start, SysTick->VAL) >= limit) {
            return PT_IO_TIMEOUT;
        }
    }
    delay_us(HALF_PERIOD_US);
    return PT_IO_OK;
#endif
}

static PtIo start_condition(bool restart)
{
    release_line(SDA);
    if (restart) {
        delay_us(HALF_PERIOD_US);
    }
    PtIo status = clock_high();
    if (status != PT_IO_OK || !line_high(SDA)) {
        return PT_IO_TIMEOUT;
    }
    pull_low(SDA);
    delay_us(HALF_PERIOD_US);
    pull_low(SCL);
    return PT_IO_OK;
}

static PtIo stop_condition(PtIo earlier)
{
    pull_low(SCL);
    pull_low(SDA);
    delay_us(HALF_PERIOD_US);
    PtIo stop = clock_high();
    release_line(SDA);
    delay_us(HALF_PERIOD_US);
    if (earlier != PT_IO_OK) {
        return earlier;
    }
    return stop == PT_IO_OK && !line_high(SDA) ? PT_IO_TIMEOUT : stop;
}

static PtIo write_bit(bool high)
{
    if (high) {
        release_line(SDA);
    } else {
        pull_low(SDA);
    }
    delay_us(HALF_PERIOD_US);
    PtIo status = clock_high();
    pull_low(SCL);
    return status;
}

static PtIo read_bit(bool *high)
{
    release_line(SDA);
    delay_us(HALF_PERIOD_US);
    PtIo status = clock_high();
    *high = line_high(SDA);
    pull_low(SCL);
    return status;
}

static PtIo write_byte(uint8_t byte)
{
    for (unsigned bit = 0; bit < 8U; ++bit) {
        PtIo status = write_bit((byte & 0x80U) != 0U);
        if (status != PT_IO_OK) {
            return status;
        }
        byte <<= 1U;
    }
    bool nack;
    PtIo status = read_bit(&nack);
    if (status == PT_IO_OK && nack) {
        return PT_IO_NACK;
    }
    return status;
}

static PtIo read_byte(uint8_t *result, bool last)
{
    uint8_t byte = 0;
    for (unsigned bit = 0; bit < 8U; ++bit) {
        bool high;
        PtIo status = read_bit(&high);
        if (status != PT_IO_OK) {
            return status;
        }
        byte = (uint8_t)((byte << 1U) | high);
    }
    *result = byte;
    return write_bit(last);
}

#if PT_RUNTIME == 5
enum TransferStage { START, ADDRESS_WRITE, REGISTER, DATA_WRITE, RESTART, ADDRESS_READ, DATA_READ, STOP };

void pt_i2c_transfer_start(PtI2cTransfer *transfer, uint8_t reg, uint8_t length, uint8_t value)
{
    *transfer = (PtI2cTransfer){.stage = START, .reg = reg, .length = length, .data = {value}};
}

bool pt_i2c_transfer_step(PtI2cTransfer *transfer)
{
    PtIo status = PT_IO_OK;
    switch (transfer->stage) {
    case START:
        status = start_condition(false);
        transfer->stage = ADDRESS_WRITE;
        break;
    case ADDRESS_WRITE:
        status = write_byte(IMU_ADDRESS << 1);
        transfer->stage = REGISTER;
        break;
    case REGISTER:
        status = write_byte(transfer->reg);
        transfer->stage = transfer->length ? RESTART : DATA_WRITE;
        break;
    case DATA_WRITE:
        status = write_byte(transfer->data[0]);
        transfer->stage = STOP;
        break;
    case RESTART:
        status = start_condition(true);
        transfer->stage = ADDRESS_READ;
        break;
    case ADDRESS_READ:
        status = write_byte((IMU_ADDRESS << 1) | 1U);
        transfer->stage = DATA_READ;
        break;
    case DATA_READ:
        status = read_byte(&transfer->data[transfer->offset], transfer->offset + 1U == transfer->length);
        if (++transfer->offset == transfer->length) {
            transfer->stage = STOP;
        }
        break;
    case STOP:
        transfer->status = stop_condition(transfer->status);
        return true;
    }
    if (status != PT_IO_OK) {
        transfer->status = status;
        transfer->stage = STOP;
    }
    return false;
}
#endif

static PtIo address_register(uint8_t reg)
{
    PtIo status = start_condition(false);
    if (status == PT_IO_OK) {
        status = write_byte(IMU_ADDRESS << 1);
    }
    if (status == PT_IO_OK) {
        status = write_byte(reg);
    }
    return status;
}

static PtIo read_registers(void *context, uint8_t reg, uint8_t *data, uint16_t length)
{
    (void)context;
    PtIo status = address_register(reg);
    if (status == PT_IO_OK) {
        status = start_condition(true);
    }
    if (status == PT_IO_OK) {
        status = write_byte((IMU_ADDRESS << 1) | 1U);
    }
    for (uint16_t offset = 0; offset < length && status == PT_IO_OK; ++offset) {
        status = read_byte(&data[offset], offset + 1U == length);
    }
    return stop_condition(status);
}

static PtIo write_register(void *context, uint8_t reg, uint8_t value)
{
    (void)context;
    PtIo status = address_register(reg);
    if (status == PT_IO_OK) {
        status = write_byte(value);
    }
    return stop_condition(status);
}

PtIo pt_i2c_gpio_probe(uint8_t address)
{
    PtIo status = start_condition(false);
    if (status == PT_IO_OK) {
        status = write_byte((uint8_t)(address << 1));
    }
    return stop_condition(status);
}

PtImuBus pt_i2c_gpio_bind(I2C_HandleTypeDef *i2c)
{
    cycles_per_us = SystemCoreClock / 1000000U;
    __HAL_I2C_DISABLE(i2c);
    GPIO_InitTypeDef pins = {
        .Pin = GPIO_PIN_8 | GPIO_PIN_9,
        .Mode = GPIO_MODE_OUTPUT_OD,
        .Pull = GPIO_NOPULL,
        .Speed = GPIO_SPEED_FREQ_LOW,
    };
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8 | GPIO_PIN_9, GPIO_PIN_RESET);
    HAL_GPIO_Init(GPIOB, &pins);
    release_line(SCL);
    release_line(SDA);
    return (PtImuBus){.context = NULL, .read = read_registers, .write = write_register};
}
