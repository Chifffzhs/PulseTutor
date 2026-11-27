#ifndef PT_I2C_GPIO_H
#define PT_I2C_GPIO_H

#include "pt_imu.h"
#include "stm32c0xx_hal.h"

PtImuBus pt_i2c_gpio_bind(I2C_HandleTypeDef *i2c);
PtIo pt_i2c_gpio_probe(uint8_t address);

#endif
