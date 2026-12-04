#include "pt_board3.h"

#include <stddef.h>
#include <string.h>
#ifdef PT_FLASH_ERASE_PROBE
#include <stdio.h>
#endif

#if PT_RUNTIME == 5 && !PT_PORT_PROBE
void pt_qp_uart_rx(void);
#endif

enum {
    RX_CAPACITY = 128,
    TX_CAPACITY = 768,
    SERIAL_RX_INTERRUPTS = USART_CR1_RXNEIE_RXFNEIE,
};

extern uint8_t _estack;
extern uint32_t _Min_Stack_Size;
extern uint32_t _pt_journal_start;

static const uint32_t stack_pattern = UINT32_C(0xa9135fcd);
static uint32_t timer_us;
static uint32_t timer_sample_ms;
static uint16_t timer_sample_count;
static USART_TypeDef *serial;
static PtSerialByte rx[RX_CAPACITY];
static volatile uint8_t rx_read;
static volatile uint8_t rx_write;
static volatile uint32_t rx_overrun;
static volatile uint32_t rx_dropped;
static char tx[TX_CAPACITY];
static volatile uint16_t tx_read;
static volatile uint16_t tx_write;
static PtFlashResult flash_result;

void pt_stack_paint(void)
{
    uintptr_t low = (uintptr_t)&_estack - (uintptr_t)&_Min_Stack_Size;
    uintptr_t high = __get_MSP() - 64U;
    for (uintptr_t address = low; address < high; address += sizeof(uint32_t)) {
        *(volatile uint32_t *)address = stack_pattern;
    }
}

uint32_t pt_stack_used(void)
{
    uintptr_t mark = (uintptr_t)&_estack - (uintptr_t)&_Min_Stack_Size;
    while (mark < (uintptr_t)&_estack && *(volatile const uint32_t *)mark == stack_pattern) {
        mark += sizeof(uint32_t);
    }
    return (uint32_t)((uintptr_t)&_estack - mark);
}

void pt_clock_start(void)
{
    __HAL_RCC_TIM3_CLK_ENABLE();
    TIM3->PSC = SystemCoreClock / 1000000U - 1U;
    TIM3->ARR = UINT16_MAX;
    TIM3->EGR = TIM_EGR_UG;
    TIM3->SR = 0;
    TIM3->CR1 = TIM_CR1_CEN;
    timer_sample_ms = HAL_GetTick();
    timer_sample_count = (uint16_t)TIM3->CNT;
}

uint32_t pt_now_us(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint32_t now_ms = HAL_GetTick();
    uint16_t count = (uint16_t)TIM3->CNT;
    uint32_t coarse_us = (now_ms - timer_sample_ms) * 1000U;
    uint16_t delta_count = (uint16_t)(count - timer_sample_count);

    /* Disambiguate wraps with elapsed milliseconds. The measured time
       still comes from TIM3, without pairing its counter with an IRQ flag. */
    int32_t delta = (int32_t)coarse_us + (int16_t)(delta_count - (uint16_t)coarse_us);
    if (delta >= 0) {
        timer_us += (uint32_t)delta;
        timer_sample_ms = now_ms;
        timer_sample_count = count;
    }
    uint32_t result = timer_us;
    __set_PRIMASK(primask);
    return result;
}

static bool flash_read(void *context, uint32_t offset, void *output, uint32_t length)
{
    uintptr_t base = (uintptr_t)context;
    memcpy(output, (const void *)(base + offset), length);
    return true;
}

static bool flash_program(void *context, uint32_t offset, uint64_t value)
{
    const uintptr_t base = (uintptr_t)context;
    flash_result = (PtFlashResult){.offset = offset, .operation = 1};
    if (HAL_FLASH_Unlock() != HAL_OK) {
        flash_result.status = HAL_ERROR;
        flash_result.error_flags = FLASH->CR;
        return false;
    }
    HAL_StatusTypeDef status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, base + offset, value);
    flash_result.status = (uint8_t)status;
    flash_result.error_flags = HAL_FLASH_GetError();
    (void)HAL_FLASH_Lock();
    return status == HAL_OK;
}

static bool flash_erase(void *context, uint8_t page)
{
    uintptr_t base = (uintptr_t)context;
#ifdef PT_FLASH_ERASE_PROBE
    const volatile uint32_t *slot1 = (const volatile uint32_t *)(base + page * FLASH_PAGE_SIZE + PT_RECORD_BYTES);
    uint32_t before = *slot1;
#endif
    flash_result = (PtFlashResult){.offset = page * FLASH_PAGE_SIZE, .operation = 2};
    if (HAL_FLASH_Unlock() != HAL_OK) {
        flash_result.status = HAL_ERROR;
        flash_result.error_flags = FLASH->CR;
        return false;
    }
    FLASH_EraseInitTypeDef erase = {
        .TypeErase = FLASH_TYPEERASE_PAGES,
        .Page = (base - FLASH_BASE) / FLASH_PAGE_SIZE + page,
        .NbPages = 1,
    };
    uint32_t page_error;
    HAL_StatusTypeDef status = HAL_FLASHEx_Erase(&erase, &page_error);
    flash_result.status = (uint8_t)status;
    flash_result.error_flags = HAL_FLASH_GetError();
    (void)HAL_FLASH_Lock();
#ifdef PT_FLASH_ERASE_PROBE
    char line[128];
    snprintf(line, sizeof line, "ERASE page=%lu status=%u first_word_slot1_before=%08lx after=%08lx fault=%08lx\r\n",
             (unsigned long)erase.Page, (unsigned)status, (unsigned long)before, (unsigned long)*slot1,
             (unsigned long)page_error);
    pt_serial_submit(line);
#endif
    return status == HAL_OK && page_error == UINT32_MAX;
}

PtFlashResult pt_flash_result(void)
{
    return flash_result;
}

#if PT_RUNTIME == 5
bool pt_flash_begin(uint32_t offset, bool erase, uint64_t value)
{
    flash_result = (PtFlashResult){.offset = offset, .operation = erase ? 2 : 1, .status = HAL_BUSY};
    if ((FLASH->SR & (FLASH_FLAG_BSY | FLASH_FLAG_CFGBSY)) != 0U || HAL_FLASH_Unlock() != HAL_OK) {
        flash_result.status = HAL_ERROR;
        flash_result.error_flags = FLASH->SR;
        return false;
    }
    FLASH->SR = FLASH_FLAG_SR_ERROR | FLASH_FLAG_EOP;
    if (erase) {
        const uint32_t page = ((uintptr_t)&_pt_journal_start - FLASH_BASE + offset) / FLASH_PAGE_SIZE;
        FLASH->CR = (FLASH->CR & ~FLASH_CR_PNB) | FLASH_CR_PER | FLASH_CR_STRT | (page << FLASH_CR_PNB_Pos);
    } else {
        volatile uint32_t *destination = (volatile uint32_t *)((uintptr_t)&_pt_journal_start + offset);
        FLASH->CR |= FLASH_CR_PG;
        destination[0] = (uint32_t)value;
        __ISB();
        destination[1] = (uint32_t)(value >> 32U);
    }
    return true;
}

bool pt_flash_poll(void)
{
    uint32_t status = FLASH->SR;
    if ((status & (FLASH_FLAG_BSY | FLASH_FLAG_CFGBSY)) != 0U) {
        return false;
    }
    flash_result.error_flags = status & FLASH_FLAG_SR_ERROR;
    flash_result.status = flash_result.error_flags ? HAL_ERROR : HAL_OK;
    FLASH->SR = flash_result.error_flags | FLASH_FLAG_EOP;
    FLASH->CR &= ~(FLASH_CR_PER | FLASH_CR_PG);
    (void)HAL_FLASH_Lock();
    return true;
}
#endif

PtFlash pt_flash_bind(void)
{
    return (PtFlash){.context = &_pt_journal_start, .read = flash_read,
                     .program = flash_program, .erase_page = flash_erase};
}

void pt_serial_start(UART_HandleTypeDef *uart)
{
    serial = uart->Instance;
    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    serial->CR1 |= SERIAL_RX_INTERRUPTS;
}

void USART2_IRQHandler(void)
{
    uint32_t flags = serial->ISR;
    if (flags & USART_ISR_ORE) {
        serial->ICR = USART_ICR_ORECF;
        ++rx_overrun;
    }
    if (flags & USART_ISR_RXNE_RXFNE) {
        uint8_t byte = (uint8_t)serial->RDR;
        uint8_t next = (rx_write + 1U) & (RX_CAPACITY - 1U);
        if (next == rx_read) {
            ++rx_dropped;
        } else {
            rx[rx_write] = (PtSerialByte){.arrival_us = pt_now_us(), .byte = byte};
            __DMB();
            rx_write = next;
#if PT_RUNTIME == 5 && !PT_PORT_PROBE
            if (byte == '\n' || byte == '\r') {
                pt_qp_uart_rx();
            }
#endif
        }
    }
#if PT_RUNTIME >= 4
    if ((flags & USART_ISR_TXE_TXFNF) && (serial->CR1 & USART_CR1_TXEIE_TXFNFIE)
        && !pt_serial_transmit_step()) {
        serial->CR1 &= ~USART_CR1_TXEIE_TXFNFIE;
    }
#endif
}

bool pt_serial_receive(PtSerialByte *input)
{
    if (rx_read == rx_write) {
        return false;
    }
    __DMB();
    *input = rx[rx_read];
    rx_read = (rx_read + 1U) & (RX_CAPACITY - 1U);
    return true;
}

bool pt_serial_submit(const char *line)
{
    size_t length = strlen(line);
    size_t free = (TX_CAPACITY + tx_read - tx_write - 1U) % TX_CAPACITY;
    if (free < length) {
        return false;
    }
    uint16_t cursor = tx_write;
    for (size_t i = 0; i < length; ++i) {
        tx[cursor] = line[i];
        cursor = (cursor + 1U) % TX_CAPACITY;
    }
    __DMB();
    tx_write = cursor;
#if PT_RUNTIME >= 4
    serial->CR1 |= USART_CR1_TXEIE_TXFNFIE;
#endif
    return true;
}

bool pt_serial_transmit_step(void)
{
    if (tx_write != tx_read && (serial->ISR & USART_ISR_TXE_TXFNF)) {
        serial->TDR = (uint8_t)tx[tx_read];
        tx_read = (tx_read + 1U) % TX_CAPACITY;
        return true;
    }
    return false;
}

uint32_t pt_serial_overrun(void)
{
    return rx_overrun;
}

uint32_t pt_serial_dropped(void)
{
    return rx_dropped;
}
