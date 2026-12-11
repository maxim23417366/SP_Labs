/**
  * @file    fake_uart_tx_port.h
  * @brief   Підміна uart_tx_port.h на ПК: регістри USART2 для виводу моделює
  *          fake_uart_tx.c. Підключається до firmware/Platform/uart_tx.c макросом
  *          PLATFORM_UART_FAKE (tests/Makefile).
  */
#ifndef FAKE_UART_TX_PORT_H
#define FAKE_UART_TX_PORT_H

#include <stdbool.h>
#include <stdint.h>

uint32_t fake_uart_tx_lock(void);
void     fake_uart_tx_unlock(uint32_t key);
bool     fake_uart_tx_ready(void);
void     fake_uart_tx_write(uint8_t b);
void     fake_uart_tx_set_irq(bool on);
bool     fake_uart_tx_irq(void);

#define uart_tx_hw_lock()       fake_uart_tx_lock()
#define uart_tx_hw_unlock(k)    fake_uart_tx_unlock(k)
#define uart_tx_hw_ready()      fake_uart_tx_ready()
#define uart_tx_hw_write(b)     fake_uart_tx_write(b)
#define uart_tx_hw_irq_on()     fake_uart_tx_set_irq(true)
#define uart_tx_hw_irq_off()    fake_uart_tx_set_irq(false)
#define uart_tx_hw_irq_is_on()  fake_uart_tx_irq()

#endif /* FAKE_UART_TX_PORT_H */
