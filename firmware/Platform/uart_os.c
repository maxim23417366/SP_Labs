/**
  ******************************************************************************
  * @file    uart_os.c
  * @brief   ЛР4 (H03): USART2 під FreeRTOS — очікування прийому і цілі рядки логу.
  *
  *          Прийом (docs/rtos-design.md §3.1, §8 п. 1): байти, як і в ЛР3, пише
  *          DMA у кільце (uart_rx.c). Задача cmd не опитує його по колу, а спить у
  *          Platform_UartRxWait(); будять її переривання DMA HT / TC і USART2 IDLE
  *          (кінець команди) через vTaskNotifyGiveFromISR. Метрики rx_overrun /
  *          rx_peak — ті самі, що в ЛР3.
  *
  *          Вивід (§3.2, mUartTx): printf / puts / putchar підмінені лінкером
  *          (--wrap). Перший символ рядка бере м'ютекс, символ «\n» — віддає, тож
  *          рядки кількох задач не перемішуються, навіть якщо рядок складають
  *          кілька printf. Формат логів не змінюється.
  ******************************************************************************
  */
#include <stdarg.h>
#include <stdio.h>

#include "board.h"
#include "platform.h"
#include "platform_os.h"

#include "FreeRTOS.h"
#include "task.h"

/* ---- прийом ------------------------------------------------------------------- */

void uart_os_rx_kick_from_isr(void);
void USART2_IRQHandler(void);

static TaskHandle_t volatile s_rx_waiter;

void Platform_UartRxWait(uint32_t timeout_ms)
{
  if (!platform_os_running())
  {
    return;
  }
  if (s_rx_waiter == NULL)
  {
    s_rx_waiter = xTaskGetCurrentTaskHandle();
  }
  /* Сповіщення-лічильник: kick, що прийшов до виклику, не губиться */
  (void)ulTaskNotifyTake(pdTRUE, (TickType_t)platform_os_ticks(timeout_ms));
}

void uart_os_rx_kick_from_isr(void)
{
  TaskHandle_t t = s_rx_waiter;
  BaseType_t woken = pdFALSE;

  if (t != NULL)
  {
    vTaskNotifyGiveFromISR(t, &woken);
    portYIELD_FROM_ISR(woken);
  }
}

/* IDLE: лінія RX мовчить один кадр після останнього байта. Прапорець знімається
 * читанням SR, потім DR. Байт DR цим не крадеться в DMA: після IDLE приймач
 * порожній, а наступна команда приходить не раніше ніж через мілісекунди. */
void USART2_IRQHandler(void)
{
  uint32_t sr = USART2->SR;

  if ((sr & USART_SR_IDLE) != 0U)
  {
    (void)USART2->DR;
    uart_os_rx_kick_from_isr();
  }
}

/* ---- вивід -------------------------------------------------------------------- */

extern volatile char g_uart_tx_last;   /* retarget.c */

int __real_printf(const char *fmt, ...);
int __real_puts(const char *s);
int __real_putchar(int c);
int __wrap_printf(const char *fmt, ...);
int __wrap_puts(const char *s);
int __wrap_putchar(int c);

static void line_begin(void)
{
  /* Продовження свого ж рядка — м'ютекс уже наш */
  if (!platform_os_held(PLATFORM_LOCK_UART_TX))
  {
    (void)platform_os_lock(PLATFORM_LOCK_UART_TX, TBD_UART_TX_LINE_MS);
  }
}

static void line_end(void)
{
  /* stdout буферизований: спершу віддати байти в UART, потім дивитись кінець рядка */
  (void)fflush(stdout);
  if (g_uart_tx_last == '\n')
  {
    platform_os_unlock(PLATFORM_LOCK_UART_TX);
  }
}

int __wrap_printf(const char *fmt, ...)
{
  va_list ap;
  int n;

  line_begin();
  va_start(ap, fmt);
  n = vprintf(fmt, ap);
  va_end(ap);
  line_end();
  return n;
}

int __wrap_puts(const char *s)
{
  int r;

  line_begin();
  r = __real_puts(s);
  line_end();
  return r;
}

int __wrap_putchar(int c)
{
  int r;

  line_begin();
  r = __real_putchar(c);
  line_end();
  return r;
}

uint32_t Platform_UartTxLockTimeouts(void)
{
  return platform_os_lock_timeouts(PLATFORM_LOCK_UART_TX);
}
