/**
  * @file    test_key_edges.c
  * @brief   ЛР4 (K06, issue #54): кільце фронтів кнопок коду — справжній Platform/key_edges.c.
  *
  *          Запуск: make -C tests run-key_edges
  */
#include "unity.h"

#include "key_edges.h"

void setUp(void)
{
  KeyEdges_Reset();
}

void tearDown(void)
{
}

static void test_empty_ring_gives_nothing(void)
{
  platform_key_edge_t e;

  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(NULL));
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Lost());
}

static void test_edges_come_out_in_order_with_all_fields(void)
{
  platform_key_edge_t e;

  KeyEdges_Push(2U, 0xFFFFFFF0U, 123U);
  KeyEdges_Push(0U, 7U, 124U);
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_UINT8(2U, e.btn);
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFF0U, e.t_cyc);
  TEST_ASSERT_EQUAL_UINT32(123U, e.t_ms);
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_UINT8(0U, e.btn);
  TEST_ASSERT_EQUAL_UINT32(7U, e.t_cyc);
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(&e));
}

static void test_take_null_discards_one_edge(void)
{
  platform_key_edge_t e;

  KeyEdges_Push(1U, 1U, 1U);
  KeyEdges_Push(3U, 2U, 2U);
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(NULL));
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_UINT8(3U, e.btn);
}

/* Переповнення: одне місце порожнє, зайві фронти йдуть у пачку кнопки, а не губляться;
 * вже покладені цілі й старші за пачку */
static void test_overflow_goes_to_burst_and_keeps_old_edges(void)
{
  platform_key_edge_t  e;
  platform_key_burst_t b;
  unsigned             n = 0U;
  unsigned             extra = 2U * PLATFORM_KEY_EDGE_QUEUE - (PLATFORM_KEY_EDGE_QUEUE - 1U);

  for (unsigned i = 0U; i < 2U * PLATFORM_KEY_EDGE_QUEUE; i++)
  {
    KeyEdges_Push(0U, 100U + i, 10U + i);
  }
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Lost());
  TEST_ASSERT_EQUAL_UINT32(1U, KeyEdges_Burst());
  TEST_ASSERT_EQUAL_UINT32(2U * PLATFORM_KEY_EDGE_QUEUE, KeyEdges_Count(0U));
  while (KeyEdges_Take(&e) != 0)
  {
    TEST_ASSERT_EQUAL_UINT32(100U + n, e.t_cyc);   /* найстаріші в кільці в порядку */
    n++;
  }
  TEST_ASSERT_EQUAL_UINT(PLATFORM_KEY_EDGE_QUEUE - 1U, n);

  /* Пачка: від першого зайвого фронту до останнього */
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_TakeBurst(&b));
  TEST_ASSERT_EQUAL_UINT8(0U, b.btn);
  TEST_ASSERT_EQUAL_UINT32(100U + n, b.first_cyc);
  TEST_ASSERT_EQUAL_UINT32(10U + n, b.first_ms);
  TEST_ASSERT_EQUAL_UINT32(100U + n + extra - 1U, b.last_cyc);
  TEST_ASSERT_EQUAL_UINT32(10U + n + extra - 1U, b.last_ms);
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_TakeBurst(&b));
}

/* Поки пачку не забрано, фронти цієї кнопки йдуть у неї навіть коли в кільці є місце (порядок);
 * після забирання кнопка знову пише в кільце, нова пачка — новий key_burst */
static void test_open_burst_keeps_taking_edges_then_new_one_starts(void)
{
  platform_key_edge_t  e;
  platform_key_burst_t b;

  for (unsigned i = 0U; i < PLATFORM_KEY_EDGE_QUEUE; i++)
  {
    KeyEdges_Push(1U, i, i);                 /* 31 в кільці + 1 у пачці */
  }
  while (KeyEdges_Take(&e) != 0)
  {
  }
  KeyEdges_Push(1U, 500U, 50U);              /* місце є, але пачка кнопки 1 відкрита */
  KeyEdges_Push(2U, 501U, 51U);              /* інша кнопка — у кільце */
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_UINT8(2U, e.btn);
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(NULL));
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_TakeBurst(&b));
  TEST_ASSERT_EQUAL_UINT8(1U, b.btn);
  TEST_ASSERT_EQUAL_UINT32(PLATFORM_KEY_EDGE_QUEUE - 1U, b.first_cyc);
  TEST_ASSERT_EQUAL_UINT32(500U, b.last_cyc);
  TEST_ASSERT_EQUAL_UINT32(1U, KeyEdges_Burst());

  KeyEdges_Push(1U, 600U, 60U);              /* пачку забрано: звичайний фронт у кільце */
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
  TEST_ASSERT_EQUAL_UINT32(600U, e.t_cyc);
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_TakeBurst(NULL));
}

/* Пачки різних кнопок — окремі записи; NULL відкидає */
static void test_bursts_of_two_buttons_and_discard(void)
{
  platform_key_burst_t b;

  for (unsigned i = 0U; i < PLATFORM_KEY_EDGE_QUEUE - 1U; i++)
  {
    KeyEdges_Push(0U, i, i);
  }
  KeyEdges_Push(2U, 1000U, 100U);
  KeyEdges_Push(3U, 1001U, 101U);
  TEST_ASSERT_EQUAL_UINT32(2U, KeyEdges_Burst());
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_TakeBurst(&b));
  TEST_ASSERT_EQUAL_UINT8(2U, b.btn);
  TEST_ASSERT_EQUAL_INT(1, KeyEdges_TakeBurst(NULL));
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_TakeBurst(&b));
}

/* Хибний номер кнопки і NoteLost — єдине, що росте у Lost */
static void test_lost_only_for_bad_button_and_note_lost(void)
{
  KeyEdges_Push(4U, 1U, 1U);
  TEST_ASSERT_EQUAL_UINT32(1U, KeyEdges_Lost());
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Count(4U));
  KeyEdges_NoteLost();
  TEST_ASSERT_EQUAL_UINT32(2U, KeyEdges_Lost());
}

/* Кільце ходить колом багато разів без втрат, якщо читач встигає */
static void test_ring_wraps_many_times(void)
{
  platform_key_edge_t e;

  for (uint32_t i = 0U; i < 10U * PLATFORM_KEY_EDGE_QUEUE; i++)
  {
    KeyEdges_Push((uint8_t)(i & 3U), i, i);
    KeyEdges_Push((uint8_t)(i & 3U), i + 1U, i);
    TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
    TEST_ASSERT_EQUAL_UINT32(i, e.t_cyc);
    TEST_ASSERT_EQUAL_INT(1, KeyEdges_Take(&e));
    TEST_ASSERT_EQUAL_UINT32(i + 1U, e.t_cyc);
  }
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Lost());
}

static void test_reset_clears_ring_and_lost(void)
{
  for (unsigned i = 0U; i < 2U * PLATFORM_KEY_EDGE_QUEUE; i++)
  {
    KeyEdges_Push(0U, i, i);
  }
  KeyEdges_NoteLost();
  TEST_ASSERT_TRUE(KeyEdges_Lost() > 0U);
  TEST_ASSERT_TRUE(KeyEdges_Burst() > 0U);
  KeyEdges_Reset();
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Lost());
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Burst());
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Count(0U));
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(NULL));
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_TakeBurst(NULL));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_empty_ring_gives_nothing);
  RUN_TEST(test_edges_come_out_in_order_with_all_fields);
  RUN_TEST(test_take_null_discards_one_edge);
  RUN_TEST(test_overflow_goes_to_burst_and_keeps_old_edges);
  RUN_TEST(test_open_burst_keeps_taking_edges_then_new_one_starts);
  RUN_TEST(test_bursts_of_two_buttons_and_discard);
  RUN_TEST(test_lost_only_for_bad_button_and_note_lost);
  RUN_TEST(test_ring_wraps_many_times);
  RUN_TEST(test_reset_clears_ring_and_lost);
  return UNITY_END();
}
