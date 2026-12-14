/**
  ******************************************************************************
  * @file    app_rtos.h
  * @brief   ЛР4 (K02, K03): задачі FreeRTOS після App_Init(); ЛР5 (K02): ядро стартує QF_run().
  ******************************************************************************
  */
#ifndef APP_RTOS_H
#define APP_RTOS_H

#include <stdint.h>

/* Створює таймери і задачі ЛР4 (статично, docs/rtos-design.md §2), які ще не стали активними
 * об'єктами. ЛР5 (K02): планувальник більше не запускає — це робить QF_run() (Core/Src/bsp.c).
 * Викликається після App_Init() і QF_init(), до QF_run(). Задачі ЛР4 зникають у K06, коли їх
 * замінять AO (docs/qp-design.md §2). */
void AppRtos_Start(void);

/* Рядок FATAL без переривань, HAL і printf (хуки ядра, Q_onError): FATAL-формати ЛР4
 * (docs/lab_4/os-scenarios.md). Викликати з вимкненими перериваннями. */
void AppRtos_FatalPuts(const char *s);
void AppRtos_FatalPutu(unsigned v);
void AppRtos_FatalFlush(void);   /* дочекатися кінця передачі останнього символу */

/* Скільки команд таймерам (EXIT_DELAY, антидребезг кнопок) Tmr Svc не прийняв — черга повна.
 * Ненульове значення не помилка: задачі fsm і buttons у цьому разі чекають самі (app_rtos.c). */
uint32_t AppRtos_TimerCommandFailures(void);

/* Точки розширення (слабкі, порожні за замовчуванням), щоб M02 і H05 не правили app_rtos.c:
 *   OsScenario_Start()   — H05: сценарії ОС; після створення всіх об'єктів, до старту планувальника
 *   AppRtos_TickExtra()  — M02 / H05: з vApplicationTickHook() (ISR тіку; без API ядра) */
void OsScenario_Start(void);
void AppRtos_TickExtra(void);

#endif /* APP_RTOS_H */
