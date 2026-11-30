/**
  ******************************************************************************
  * @file    key_edges.h
  * @brief   ЛР4 (K06, issue #54): кільце фронтів кнопок коду (внутрішнє для Platform/).
  *
  *          Один записувач (ISR EXTI) і один читач (задача buttons або цикл). Файл
  *          без HAL, тому той самий key_edges.c збирається на ПК (tests/unit/
  *          test_key_edges.c). Переповнення не мовчазне: фронт відкидається,
  *          лічильник KeyEdges_Lost() росте (його віддає Platform_KeyLost()).
  ******************************************************************************
  */
#ifndef KEY_EDGES_H
#define KEY_EDGES_H

#include <stdint.h>

#include "platform.h"

void     KeyEdges_Reset(void);
/* З ISR: покласти фронт кнопки btn (0..3). Повна черга — фронт втрачено, Lost++. */
void     KeyEdges_Push(uint8_t btn, uint32_t t_cyc, uint32_t t_ms);
/* Із циклу / задачі: 1 — фронт забрано в *e (NULL — просто відкинути), 0 — порожньо. */
int      KeyEdges_Take(platform_key_edge_t *e);
uint32_t KeyEdges_Lost(void);

#endif /* KEY_EDGES_H */
