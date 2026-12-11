/**
  ******************************************************************************
  * @file    retarget.c
  * @brief   printf → USART2 (ST-LINK VCP).
  *
  *          Згенерований CubeMX syscalls.c передає кожен символ printf у
  *          __io_putchar(). Без цієї функції printf ішов би в нікуди.
  *          ЛР4: символ не відправляється тут циклом очікування, а лягає в кільце
  *          (uart_os.c, uart_tx.c).
  ******************************************************************************
  */
#include "board.h"

int __io_putchar(int ch);
void uart_os_putc(uint8_t c);

/* Без ОС (тест periph_check на ПК): символ одразу в HAL. У прошивці цю функцію
 * заміщає сильна uart_os_putc з uart_os.c — кільце і переривання TXE. */
__attribute__((weak)) void uart_os_putc(uint8_t c)
{
  HAL_UART_Transmit(BOARD_LOG_UART, &c, 1U, BOARD_UART_TIMEOUT_MS);
}

/* ЛР4 (H03): останній відправлений символ — uart_os.c за ним бачить кінець рядка */
volatile char g_uart_tx_last;

int __io_putchar(int ch)
{
  uint8_t c = (uint8_t)ch;

  g_uart_tx_last = (char)c;
  uart_os_putc(c);
  return ch;
}
