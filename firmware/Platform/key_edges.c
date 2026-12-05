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
static volatile uint32_t   s_lost;       /* пише ISR (хибний btn) */
static volatile uint32_t   s_lost_app;   /* пише задача (NoteLost) */
static volatile uint32_t   s_burst;      /* пачок, що почались як переповнення (пише ISR) */
static volatile uint32_t   s_edges[PLATFORM_KEY_COUNT];

/* Запис пачки кнопки. cnt пише лише ISR, ack — лише читач: кожну змінну пише один бік, тож
 * критична секція не потрібна. cnt != ack — є неспожита пачка. */
typedef struct
{
  volatile uint32_t cnt;
  volatile uint32_t ack;
  volatile uint32_t first_cyc;
  volatile uint32_t first_ms;
  volatile uint32_t last_cyc;
  volatile uint32_t last_ms;
} burst_t;

static burst_t s_bst[PLATFORM_KEY_COUNT];

void KeyEdges_Reset(void)
{
  s_head = 0U;
  s_tail = 0U;
  s_lost = 0U;
  s_lost_app = 0U;
  s_burst = 0U;
  for (uint8_t i = 0U; i < PLATFORM_KEY_COUNT; i++)
  {
    s_edges[i] = 0U;
    s_bst[i].cnt = 0U;
    s_bst[i].ack = 0U;
    s_bst[i].first_cyc = 0U;
    s_bst[i].first_ms = 0U;
    s_bst[i].last_cyc = 0U;
    s_bst[i].last_ms = 0U;
  }
}

void KeyEdges_Push(uint8_t btn, uint32_t t_cyc, uint32_t t_ms)
{
  uint8_t next = (uint8_t)((s_head + 1U) & KEY_EDGE_MASK);
  burst_t *p;

  if (btn >= PLATFORM_KEY_COUNT)
  {
    s_lost++;
    return;
  }
  p = &s_bst[btn];
  s_edges[btn]++;
  if ((p->cnt != p->ack) || (next == s_tail))
  {
    /* Кільце повне або пачка цієї кнопки вже відкрита: фронт — у запис пачки */
    if (p->cnt == p->ack)
    {
      p->first_cyc = t_cyc;
      p->first_ms = t_ms;
      s_burst++;
    }
    p->last_cyc = t_cyc;
    p->last_ms = t_ms;
    __atomic_signal_fence(__ATOMIC_SEQ_CST);   /* спершу поля, потім cnt */
    p->cnt++;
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

int KeyEdges_TakeBurst(platform_key_burst_t *b)
{
  for (uint8_t i = 0U; i < PLATFORM_KEY_COUNT; i++)
  {
    burst_t *p = &s_bst[i];
    uint32_t c = p->cnt;
    platform_key_burst_t t;

    if (c == p->ack)
    {
      continue;
    }
    t.btn = i;
    t.first_cyc = p->first_cyc;
    t.first_ms = p->first_ms;
    t.last_cyc = p->last_cyc;
    t.last_ms = p->last_ms;
    if (p->cnt != c)
    {
      continue;   /* ISR дописала під час читання: заберемо наступним проходом (вона й розбудить) */
    }
    p->ack = c;
    if (b != NULL)
    {
      *b = t;
    }
    return 1;
  }
  return 0;
}

void KeyEdges_NoteLost(void)
{
  s_lost_app++;
}

uint32_t KeyEdges_Lost(void)
{
  return s_lost + s_lost_app;
}

uint32_t KeyEdges_Burst(void)
{
  return s_burst;
}

uint32_t KeyEdges_Count(uint8_t btn)
{
  return (btn < PLATFORM_KEY_COUNT) ? s_edges[btn] : 0U;
}
