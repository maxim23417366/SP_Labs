/**
  ******************************************************************************
  * @file    uart_tx.c
  * @brief   ЛР4: вивід USART2 через кільце і переривання TXE (див. uart_tx.h).
  *
  *          Лічильники head (пише задача) і tail (читає переривання або Drain)
  *          монотонні, індекс у кільці — молодші біти. Head і tail змінюються з
  *          вимкненими перериваннями, тож задача і обробник не перетинаються.
  ******************************************************************************
  */
#include "uart_tx.h"

#ifdef PLATFORM_UART_FAKE
#include "fake_uart_tx_port.h"
#else
#include "uart_tx_port.h"
#endif

#define MASK  (UART_TX_BUF - 1U)

static uint8_t           s_buf[UART_TX_BUF];
static volatile uint32_t s_head;   /* скільки байтів покладено */
static volatile uint32_t s_tail;   /* скільки відправлено */

bool UartTx_Put(uint8_t c)
{
  uint32_t key = uart_tx_hw_lock();
  bool ok = (s_head - s_tail) < UART_TX_BUF;

  if (ok)
  {
    s_buf[s_head & MASK] = c;
    s_head++;
  }
  uart_tx_hw_unlock(key);
  return ok;
}

void UartTx_Kick(void)
{
  uint32_t key = uart_tx_hw_lock();

  if (s_head != s_tail)
  {
    uart_tx_hw_irq_on();
  }
  uart_tx_hw_unlock(key);
}

void UartTx_Drain(void)
{
  uint32_t key = uart_tx_hw_lock();

  /* Після цього переривання байтів не бере: тут ми єдиний читач кільця */
  uart_tx_hw_irq_off();
  uart_tx_hw_unlock(key);

  while (s_tail != s_head)
  {
    while (!uart_tx_hw_ready())
    {
    }
    uart_tx_hw_write(s_buf[s_tail & MASK]);
    s_tail++;
  }
}

uint32_t UartTx_Pending(void)
{
  return s_head - s_tail;
}

bool UartTx_Irq(void)
{
  uint32_t left;

  if (!uart_tx_hw_irq_is_on() || !uart_tx_hw_ready())
  {
    return false;
  }
  if (s_tail != s_head)
  {
    uart_tx_hw_write(s_buf[s_tail & MASK]);
    s_tail++;
  }
  left = s_head - s_tail;
  if (left == 0U)
  {
    uart_tx_hw_irq_off();
  }
  /* Будити рівно раз на перетин половини, а не на кожен байт */
  return (left == 0U) || (left == (UART_TX_BUF / 2U) - 1U);
}
