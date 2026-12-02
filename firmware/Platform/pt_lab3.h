#ifndef PT_LAB3_H
#define PT_LAB3_H

#include "stm32c0xx_hal.h"

void pt_stack_paint(void);
void pt_lab3_run(ADC_HandleTypeDef *adc, I2C_HandleTypeDef *i2c, UART_HandleTypeDef *uart);

#endif
