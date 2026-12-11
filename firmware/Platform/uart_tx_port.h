/**
  ******************************************************************************
  * @file    uart_tx_port.h
  * @brief   ЛР4: регістри USART2 для виводу (uart_tx.c). Включається лише з
  *          uart_tx.c; на ПК замість нього tests/doubles/fake_uart_tx_port.h
  *          (макрос PLATFORM_UART_FAKE).
  *
  *          Переривання USART2 (пріоритет 15) уже ввімкнене прийомом (uart_rx_port.h:
  *          IDLE), тому тут вмикається лише TXEIE. CR1 змінює і задача, і
  *          переривання, тож задача робить це з вимкненими перериваннями
  *          (uart_tx_hw_lock / unlock).
  ******************************************************************************
  */
#ifndef UART_TX_PORT_H
#define UART_TX_PORT_H

#include "main.h"

static inline uint32_t uart_tx_hw_lock(void)
{
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  return primask;
}

static inline void uart_tx_hw_unlock(uint32_t primask)
{
  __set_PRIMASK(primask);
}

static inline bool uart_tx_hw_ready(void)       { return (USART2->SR & USART_SR_TXE) != 0U; }
static inline void uart_tx_hw_write(uint8_t b)  { USART2->DR = b; }
static inline void uart_tx_hw_irq_on(void)      { USART2->CR1 |= USART_CR1_TXEIE; }
static inline void uart_tx_hw_irq_off(void)     { USART2->CR1 &= ~USART_CR1_TXEIE; }
static inline bool uart_tx_hw_irq_is_on(void)   { return (USART2->CR1 & USART_CR1_TXEIE) != 0U; }

#endif /* UART_TX_PORT_H */
