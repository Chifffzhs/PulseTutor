#ifndef PT_I2C_GPIO_H
#define PT_I2C_GPIO_H

#include <stdbool.h>

#include "pt_imu.h"
#include "stm32c0xx_hal.h"

PtImuBus pt_i2c_gpio_bind(I2C_HandleTypeDef *i2c);
#if PT_RUNTIME == 5
typedef struct {
    uint8_t stage;
    uint8_t reg;
    uint8_t offset;
    uint8_t length;
    uint8_t data[6];
    PtIo status;
} PtI2cTransfer;

void pt_i2c_transfer_start(PtI2cTransfer *transfer, uint8_t reg, uint8_t length, uint8_t value);
bool pt_i2c_transfer_step(PtI2cTransfer *transfer);
#endif
PtIo pt_i2c_gpio_probe(uint8_t address);

#endif
