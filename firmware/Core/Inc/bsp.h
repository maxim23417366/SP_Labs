/**
  ******************************************************************************
  * @file    bsp.h
  * @brief   ЛР5 (K02): BSP для QP/C поверх FreeRTOS — старт фреймворку, хуки QF,
  *          часові події з хука тіку. Єдине місце, де AO-частина бачить FreeRTOS
  *          (методичка ЛР5 §4.1, п. 9; docs/qp-design.md §7).
  ******************************************************************************
  */
#ifndef BSP_H
#define BSP_H

/* Після App_Init(): QF_init(), об'єкти й задачі ЛР4, що ще не стали AO (AppRtos_Start),
 * старт AO, QF_run() → QF_onStartup() → vTaskStartScheduler(). Не повертається. */
void BSP_Run(void);

/* З vApplicationTickHook() (ISR тіку): QTIMEEVT_TICK_FROM_ISR + portYIELD_FROM_ISR */
void BSP_TickHook(void);

#endif /* BSP_H */
