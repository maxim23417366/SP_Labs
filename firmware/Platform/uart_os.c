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
  *
  *          Байти рядка не відправляються циклом очікування: __io_putchar кладе їх
  *          у кільце uart_tx.c, а відправляє переривання TXE. Коли кільце повне,
  *          задача спить на семафорі, поки переривання не звільнить половину.
  *          Там, де спати не можна (до старту ядра, у перериванні, у критичній
  *          секції, при призупиненому планувальнику, у FATAL), — UartTx_Drain().
  ******************************************************************************
  */
#include <stdarg.h>
#include <stdio.h>

#include "board.h"
#include "platform.h"
#include "platform_os.h"

#include "uart_rx.h"
#include "uart_tx.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

/* ---- прийом ------------------------------------------------------------------- */

void uart_os_rx_kick_from_isr(void);
void USART2_IRQHandler(void);
static void tx_wake_from_isr(void);

static TaskHandle_t volatile s_rx_waiter;
static const platform_uart_owner_t *volatile s_owner;   /* ЛР5 (H04): AO Console */

void Platform_UartSetOwner(const platform_uart_owner_t *owner)
{
  s_owner = owner;
}

void Platform_UartRxKick(void)
{
  TaskHandle_t t = s_rx_waiter;

  if (t != NULL)
  {
    (void)xTaskNotifyGive(t);
  }
}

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

  if (s_owner != NULL)
  {
    s_owner->rx_isr();
    return;
  }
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
  if (UartTx_Irq())
  {
    if (s_owner != NULL)
    {
      s_owner->tx_isr();
    }
    tx_wake_from_isr();   /* задача, що почала чекати ще до появи власника */
  }
}

/* ---- вивід -------------------------------------------------------------------- */

/* Скільки чекати місця в кільці перед повторною спробою: страховка, якщо
 * пробудження з переривання розминулося з прапорцем s_tx_waiting */
#define UART_TX_WAIT_MS  2U

static StaticSemaphore_t  s_tx_sem_buf;
static SemaphoreHandle_t  s_tx_sem;
static volatile uint8_t   s_tx_waiting;

static void tx_wake_from_isr(void)
{
  BaseType_t woken = pdFALSE;

  if ((s_tx_waiting != 0U) && (s_tx_sem != NULL))
  {
    s_tx_waiting = 0U;
    (void)xSemaphoreGiveFromISR(s_tx_sem, &woken);
    portYIELD_FROM_ISR(woken);
  }
}

/* Задача, планувальник працює, переривання не вимкнені: можна спати */
static bool tx_can_block(void)
{
  return platform_os_running() && (__get_IPSR() == 0U) && (__get_PRIMASK() == 0U) &&
         (__get_BASEPRI() == 0U);
}

void uart_os_putc(uint8_t c);

/* ЛР5 (H04): рядок printf збирається тут під mUartTx (line_begin / line_end) і йде власнику
 * цілим; довший за буфер — частинами поспіль */
#define OWNER_LINE  128U
static char   s_line[OWNER_LINE];
static size_t s_line_len;

static void owner_putc(uint8_t c)
{
  s_line[s_line_len++] = (char)c;
  if ((c == (uint8_t)'\n') || (s_line_len == sizeof(s_line)))
  {
    size_t n = s_line_len;

    s_line_len = 0U;
    s_owner->write(s_line, n);
  }
}

/* Один символ printf (retarget.c) */
void uart_os_putc(uint8_t c)
{
  if (!tx_can_block())
  {
    while (!UartTx_Put(c))
    {
      UartTx_Drain();
    }
    UartTx_Drain();
    return;
  }
  if (s_owner != NULL)
  {
    owner_putc(c);
    return;
  }
  if (s_tx_sem == NULL)
  {
    taskENTER_CRITICAL();
    if (s_tx_sem == NULL)
    {
      s_tx_sem = xSemaphoreCreateBinaryStatic(&s_tx_sem_buf);
    }
    taskEXIT_CRITICAL();
  }
  while (!UartTx_Put(c))
  {
    s_tx_waiting = 1U;
    UartTx_Kick();
    (void)xSemaphoreTake(s_tx_sem, (TickType_t)platform_os_ticks(UART_TX_WAIT_MS));
  }
  UartTx_Kick();
}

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

int Platform_UartGetChar(void)
{
  return (s_owner != NULL) ? s_owner->get_char() : UartRx_Get();
}

uint32_t Platform_UartTxFree(void)
{
  return UART_TX_BUF - UartTx_Pending();
}

void Platform_UartTxWrite(const char *text, size_t len)
{
  for (size_t i = 0U; i < len; i++)
  {
    (void)UartTx_Put((uint8_t)text[i]);
  }
  UartTx_Kick();
}

uint32_t Platform_UartTxLockTimeouts(void)
{
  return platform_os_lock_timeouts(PLATFORM_LOCK_UART_TX);
}
