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

/* Переповнення: одне місце порожнє, зайві фронти відкидаються й лічаться; вже покладені цілі */
static void test_overflow_counts_lost_and_keeps_old_edges(void)
{
  platform_key_edge_t e;
  unsigned            n = 0U;

  for (unsigned i = 0U; i < 2U * PLATFORM_KEY_EDGE_QUEUE; i++)
  {
    KeyEdges_Push(0U, i, i);
  }
  TEST_ASSERT_EQUAL_UINT32(2U * PLATFORM_KEY_EDGE_QUEUE - (PLATFORM_KEY_EDGE_QUEUE - 1U), KeyEdges_Lost());
  while (KeyEdges_Take(&e) != 0)
  {
    TEST_ASSERT_EQUAL_UINT32(n, e.t_cyc);   /* найстаріші збережено, нові відкинуто */
    n++;
  }
  TEST_ASSERT_EQUAL_UINT(PLATFORM_KEY_EDGE_QUEUE - 1U, n);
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
  TEST_ASSERT_TRUE(KeyEdges_Lost() > 0U);
  KeyEdges_Reset();
  TEST_ASSERT_EQUAL_UINT32(0U, KeyEdges_Lost());
  TEST_ASSERT_EQUAL_INT(0, KeyEdges_Take(NULL));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_empty_ring_gives_nothing);
  RUN_TEST(test_edges_come_out_in_order_with_all_fields);
  RUN_TEST(test_take_null_discards_one_edge);
  RUN_TEST(test_overflow_counts_lost_and_keeps_old_edges);
  RUN_TEST(test_ring_wraps_many_times);
  RUN_TEST(test_reset_clears_ring_and_lost);
  return UNITY_END();
}
