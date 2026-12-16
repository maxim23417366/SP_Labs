/**
  ******************************************************************************
  * @file    ao_buttons.h
  * @brief   ЛР5 (K04): AO Buttons — B1 і код з чотирьох кнопок замість задачі buttons ЛР4
  *          і таймера tmrKeyDeb (docs/qp-design.md §2, пріоритет 9).
  *
  *          Логіка та сама, що в ЛР4: sl_buttons.c (антидребезг за часом, серії фронтів, акорди,
  *          тайм-аут коду) через AppTasks_ButtonsPass() — з тими самими вимірами (пара
  *          btn_b1_press → btn_b1_handled, STAT buttons). Змінилось, хто будить прохід:
  *            BTN_EDGE    — подія з EXTI кнопок (Platform_IrqWake, bsp.c): фронт уже в кільці
  *                          key_edges.c або мітка B1 у perf, подія лише будить;
  *            BTN_TIMEOUT — часова подія на найближчий дедлайн (SmartLock_ButtonsNextDueMs):
  *                          кінець антидребезгу або тайм-аут коду.
  *          Стани: idle (дедлайнів немає), debouncing (BTN_TIMEOUT взведено).
  *          LOCK_REQ, CODE_OK, CODE_WRONG ідуть до Lock (SmartLock_PostEvent → LockEvt).
  ******************************************************************************
  */
#ifndef AO_BUTTONS_H
#define AO_BUTTONS_H

#include <stdint.h>

#include "ao.h"

typedef struct
{
    uint32_t passes;      /* проходів sl_buttons */
    uint32_t timeouts;    /* з них за BTN_TIMEOUT */
} buttons_stats_t;

void Buttons_ctor(void);
void Buttons_Stats(buttons_stats_t *out);

#endif /* AO_BUTTONS_H */
