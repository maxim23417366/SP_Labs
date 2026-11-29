/**
  ******************************************************************************
  * @file    key_edges.c
  * @brief   ЛР4 (K06, issue #54): кільце фронтів кнопок коду (див. key_edges.h).
  ******************************************************************************
  */
#include "key_edges.h"

#define KEY_EDGE_MASK   (PLATFORM_KEY_EDGE_QUEUE - 1U)

_Static_assert((PLATFORM_KEY_EDGE_QUEUE & (PLATFORM_KEY_EDGE_QUEUE - 1U)) == 0U,
               "PLATFORM_KEY_EDGE_QUEUE: степінь двійки");
_Static_assert(PLATFORM_KEY_EDGE_QUEUE <= 128U, "індекси кільця — uint8_t");

static platform_key_edge_t s_ring[PLATFORM_KEY_EDGE_QUEUE];
static volatile uint8_t    s_head;   /* пише ISR */
static volatile uint8_t    s_tail;   /* пише читач */
static volatile uint32_t   s_lost;

void KeyEdges_Reset(void)
{
  s_head = 0U;
  s_tail = 0U;
  s_lost = 0U;
}

void KeyEdges_Push(uint8_t btn, uint32_t t_cyc, uint32_t t_ms)
{
  uint8_t next = (uint8_t)((s_head + 1U) & KEY_EDGE_MASK);

  if (next == s_tail)
  {
    s_lost++;
    return;
  }
  s_ring[s_head].btn   = btn;
  s_ring[s_head].t_cyc = t_cyc;
  s_ring[s_head].t_ms  = t_ms;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);   /* спершу запис, потім індекс */
  s_head = next;
}

int KeyEdges_Take(platform_key_edge_t *e)
{
  if (s_tail == s_head)
  {
    return 0;
  }
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (e != NULL)
  {
    *e = s_ring[s_tail];
  }
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  s_tail = (uint8_t)((s_tail + 1U) & KEY_EDGE_MASK);
  return 1;
}

uint32_t KeyEdges_Lost(void)
{
  return s_lost;
}
