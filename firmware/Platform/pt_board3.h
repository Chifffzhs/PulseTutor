#ifndef PT_BOARD3_H
#define PT_BOARD3_H

#include "pt_journal.h"
#include "stm32c0xx_hal.h"

typedef struct {
    uint32_t arrival_us;
    uint8_t byte;
} PtSerialByte;

void pt_clock_start(void);
uint32_t pt_now_us(void);
uint32_t pt_stack_used(void);
typedef struct {
    uint32_t offset;
    uint32_t error_flags;
    uint8_t operation;
    uint8_t status;
} PtFlashResult;

PtFlash pt_flash_bind(void);
PtFlashResult pt_flash_result(void);
#if PT_RUNTIME == 5
bool pt_flash_begin(uint32_t offset, bool erase, uint64_t value);
bool pt_flash_poll(void);
#endif
void pt_serial_start(UART_HandleTypeDef *uart);
bool pt_serial_receive(PtSerialByte *input);
bool pt_serial_submit(const char *line);
bool pt_serial_transmit_step(void);
uint32_t pt_serial_overrun(void);
uint32_t pt_serial_dropped(void);

#endif
