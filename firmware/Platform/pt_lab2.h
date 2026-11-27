#ifndef PT_LAB2_H
#define PT_LAB2_H

#include "stm32c0xx_hal.h"

void pt_lab2_run(ADC_HandleTypeDef *adc, I2C_HandleTypeDef *i2c, UART_HandleTypeDef *uart);

#endif
