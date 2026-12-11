/**
  * @file    fake_uart_tx.h
  * @brief   Керування моделлю USART2 TX з тесту (test_uart_tx.c).
  */
#ifndef FAKE_UART_TX_H
#define FAKE_UART_TX_H

#include <stdbool.h>
#include <stdint.h>

#define FAKE_UART_TX_OUT  8192U

/* auto_ready: true — TXE стає 1 одразу після запису (лінія «миттєва») */
void           fake_uart_tx_reset(bool auto_ready);
void           fake_uart_tx_shift(void);          /* лінія відправила байт: TXE = 1 */
const uint8_t *fake_uart_tx_out(uint32_t *n);     /* що вже записано в DR */
uint32_t       fake_uart_tx_lock_depth(void);     /* 0 — усі lock закриті */

#endif /* FAKE_UART_TX_H */
