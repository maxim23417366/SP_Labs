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

#include <stdbool.h>
#include <stdint.h>

/* Після App_Init(): QF_init(), об'єкти й задачі ЛР4, що ще не стали AO (AppRtos_Start),
 * старт AO, QF_run() → QF_onStartup() → vTaskStartScheduler(). Не повертається. */
void BSP_Run(void);

/* З vApplicationTickHook() (ISR тіку): QTIMEEVT_TICK_FROM_ISR + portYIELD_FROM_ISR */
void BSP_TickHook(void);

/* EXTI → AO (K04): скільки пробуджень Buttons / Security не надіслано — черга AO повна */
uint32_t BSP_IrqWakeLost(void);

/* Задача, що знімає кадр, на межах вікна зйомки: публікує CAPTURE_WIN_OPEN / CLOSE. У K05 це
 * робитиме сама AO Camera. */
void BSP_CaptureWindow(bool open);

/* H06: поля збірки сценарію в рядку FATAL q_error (Q_onError); у звичайній прошивці порожня */
void QpScenario_FatalExtra(void);

/* H06: збірка сценарію QP (Core/Src/qp_scenario.c, make build QP_SCENARIO=N) — після старту всіх
 * AO, до QF_run(). Друкує рядок QP_SCENARIO і заводить свої AO / задачі; у звичайній прошивці порожня */
void QpScenario_Start(void);

#endif /* BSP_H */
