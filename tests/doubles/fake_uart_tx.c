/**
  * @file    fake_uart_tx.c
  * @brief   Модель USART2 TX для test_uart_tx: регістр DR приймає байт, коли TXE = 1;
  *          тест сам вирішує, коли лінія «відправила» байт (fake_uart_tx_shift).
  */
#include <string.h>

#include "fake_uart_tx.h"
#include "fake_uart_tx_port.h"

static uint8_t  s_out[FAKE_UART_TX_OUT];
static uint32_t s_out_n;
static bool     s_txe;
static bool     s_irq;
static bool     s_auto;      /* TXE одразу знову 1 після запису */
static uint32_t s_locked;    /* вкладеність lock/unlock — перевірка парності */

void fake_uart_tx_reset(bool auto_ready)
{
  memset(s_out, 0, sizeof(s_out));
  s_out_n  = 0U;
  s_txe    = true;
  s_irq    = false;
  s_auto   = auto_ready;
  s_locked = 0U;
}

uint32_t fake_uart_tx_lock(void)
{
  return s_locked++;
}

void fake_uart_tx_unlock(uint32_t key)
{
  s_locked = key;
}

uint32_t fake_uart_tx_lock_depth(void)
{
  return s_locked;
}

bool fake_uart_tx_ready(void)
{
  return s_txe;
}

void fake_uart_tx_write(uint8_t b)
{
  if (s_out_n < FAKE_UART_TX_OUT)
  {
    s_out[s_out_n] = b;
  }
  s_out_n++;
  s_txe = s_auto;
}

void fake_uart_tx_shift(void)
{
  s_txe = true;
}

void fake_uart_tx_set_irq(bool on)
{
  s_irq = on;
}

bool fake_uart_tx_irq(void)
{
  return s_irq;
}

const uint8_t *fake_uart_tx_out(uint32_t *n)
{
  *n = s_out_n;
  return s_out;
}
