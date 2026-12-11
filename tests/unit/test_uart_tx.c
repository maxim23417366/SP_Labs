/**
  * @file    test_uart_tx.c
  * @brief   ЛР4: вивід USART2 через кільце і переривання TXE (firmware/Platform/uart_tx.c)
  *          на моделі регістрів (fake_uart_tx.c).
  *
  *          Дефект, який закриває uart_tx.c: printf відправляв кожен символ циклом
  *          очікування, і під потоком команд 20 Гц (I06, S3check-load-rtos на d62755e)
  *          cmd і logger займали CPU пачками до 0,3 с — камера з пріоритетом 1 не
  *          встигала: 0 / 15 кадрів записано, LOG,ERR у журналі.
  */
#include <string.h>

#include "unity.h"
#include "uart_tx.h"
#include "fake_uart_tx.h"
#include "fake_uart_tx_port.h"

#define HALF  (UART_TX_BUF / 2U)

void setUp(void)
{
  fake_uart_tx_reset(true);
  UartTx_Drain();             /* кільце статичне: прибрати залишок попереднього тесту */
  fake_uart_tx_reset(true);
}

void tearDown(void)
{
}

static void put_str(const char *s)
{
  while (*s != '\0')
  {
    TEST_ASSERT_TRUE(UartTx_Put((uint8_t)*s));
    s++;
  }
}

static void assert_out(const char *expected)
{
  uint32_t n;
  const uint8_t *out = fake_uart_tx_out(&n);

  TEST_ASSERT_EQUAL_UINT32(strlen(expected), n);
  TEST_ASSERT_EQUAL_MEMORY(expected, out, n);
}

/* Без ядра (до старту, FATAL): Drain відправляє все по порядку й вимикає TXE */
static void test_drain_sends_everything_in_order(void)
{
  put_str("PONG seq=1\r\n");
  TEST_ASSERT_EQUAL_UINT32(12U, UartTx_Pending());

  UartTx_Drain();

  assert_out("PONG seq=1\r\n");
  TEST_ASSERT_EQUAL_UINT32(0U, UartTx_Pending());
  TEST_ASSERT_FALSE(fake_uart_tx_irq());
  TEST_ASSERT_EQUAL_UINT32(0U, fake_uart_tx_lock_depth());
}

/* Kick вмикає TXE лише коли є що слати; переривання шле по байту і вимикає TXE в кінці */
static void test_irq_sends_byte_per_interrupt_and_stops_when_empty(void)
{
  UartTx_Kick();
  TEST_ASSERT_FALSE(fake_uart_tx_irq());

  put_str("OK\n");
  UartTx_Kick();
  TEST_ASSERT_TRUE(fake_uart_tx_irq());

  TEST_ASSERT_FALSE(UartTx_Irq());
  TEST_ASSERT_FALSE(UartTx_Irq());
  TEST_ASSERT_TRUE(UartTx_Irq());          /* кільце порожнє — будити */
  TEST_ASSERT_FALSE(fake_uart_tx_irq());
  assert_out("OK\n");

  TEST_ASSERT_FALSE(UartTx_Irq());         /* TXE вимкнено — нічого */
  assert_out("OK\n");
}

/* Лінія ще шле попередній байт (TXE = 0): переривання не пише в DR */
static void test_irq_waits_for_txe(void)
{
  fake_uart_tx_reset(false);
  put_str("AB");
  UartTx_Kick();

  TEST_ASSERT_FALSE(UartTx_Irq());         /* A */
  TEST_ASSERT_FALSE(UartTx_Irq());         /* TXE = 0 — B чекає */
  assert_out("A");

  fake_uart_tx_shift();
  TEST_ASSERT_TRUE(UartTx_Irq());
  assert_out("AB");
}

/* Повне кільце не приймає байт (задача спатиме), місце з'являється після переривання */
static void test_full_ring_rejects_until_irq_frees_space(void)
{
  for (uint32_t i = 0U; i < UART_TX_BUF; i++)
  {
    TEST_ASSERT_TRUE(UartTx_Put((uint8_t)i));
  }
  TEST_ASSERT_FALSE(UartTx_Put(0xAAU));
  TEST_ASSERT_EQUAL_UINT32(UART_TX_BUF, UartTx_Pending());

  UartTx_Kick();
  (void)UartTx_Irq();
  TEST_ASSERT_TRUE(UartTx_Put(0xAAU));
  TEST_ASSERT_FALSE(UartTx_Put(0xBBU));
}

/* Задачу, що чекає місця, будять двічі на все кільце: на половині й наприкінці,
 * а не на кожен байт */
static void test_wakes_at_half_and_at_empty_only(void)
{
  uint32_t wakes = 0U;
  uint32_t first_wake_left = 0U;

  for (uint32_t i = 0U; i < UART_TX_BUF; i++)
  {
    (void)UartTx_Put((uint8_t)i);
  }
  UartTx_Kick();
  while (fake_uart_tx_irq())
  {
    if (UartTx_Irq())
    {
      if (wakes == 0U)
      {
        first_wake_left = UartTx_Pending();
      }
      wakes++;
    }
  }
  TEST_ASSERT_EQUAL_UINT32(2U, wakes);
  TEST_ASSERT_EQUAL_UINT32(HALF - 1U, first_wake_left);
  TEST_ASSERT_EQUAL_UINT32(0U, UartTx_Pending());
}

/* FATAL посеред рядка: частину вже відправило переривання, решту — Drain, без пропусків
 * і повторів; кільце після переходу через кінець масиву теж по порядку */
static void test_drain_after_irq_and_wraparound_keeps_order(void)
{
  static char expect[UART_TX_BUF + 64U];
  uint32_t n = 0U;

  /* зсунути head/tail ближче до кінця масиву */
  for (uint32_t i = 0U; i < UART_TX_BUF - 5U; i++)
  {
    (void)UartTx_Put('x');
  }
  UartTx_Drain();
  fake_uart_tx_reset(true);

  for (uint32_t i = 0U; i < 40U; i++)
  {
    expect[n] = (char)('a' + (i % 26U));
    TEST_ASSERT_TRUE(UartTx_Put((uint8_t)expect[n]));
    n++;
  }
  expect[n] = '\0';

  UartTx_Kick();
  for (uint32_t i = 0U; i < 7U; i++)
  {
    (void)UartTx_Irq();
  }
  UartTx_Drain();

  assert_out(expect);
  TEST_ASSERT_FALSE(fake_uart_tx_irq());
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_drain_sends_everything_in_order);
  RUN_TEST(test_irq_sends_byte_per_interrupt_and_stops_when_empty);
  RUN_TEST(test_irq_waits_for_txe);
  RUN_TEST(test_full_ring_rejects_until_irq_frees_space);
  RUN_TEST(test_wakes_at_half_and_at_empty_only);
  RUN_TEST(test_drain_after_irq_and_wraparound_keeps_order);
  return UNITY_END();
}
