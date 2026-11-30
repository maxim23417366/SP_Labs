/**
  ******************************************************************************
  * @file    app_rtos.h
  * @brief   ЛР4 (K02, K03): старт ядра FreeRTOS після App_Init().
  ******************************************************************************
  */
#ifndef APP_RTOS_H
#define APP_RTOS_H

#include <stdint.h>

/* Створює таймер і задачі (статично, docs/rtos-design.md §2) і запускає планувальник.
 * Не повертається. Викликається після App_Init(): та лишається місцем ініціалізації
 * пристроїв і self-test до старту ядра. */
void AppRtos_Start(void);

/* Скільки команд таймерам (EXIT_DELAY, антидребезг кнопок) Tmr Svc не прийняв — черга повна.
 * Ненульове значення не помилка: задачі fsm і buttons у цьому разі чекають самі (app_rtos.c). */
uint32_t AppRtos_TimerCommandFailures(void);

/* Точки розширення (слабкі, порожні за замовчуванням), щоб M02 і H05 не правили app_rtos.c:
 *   OsScenario_Start()   — H05: сценарії ОС; після створення всіх об'єктів, до vTaskStartScheduler()
 *   AppRtos_TickExtra()  — M02 / H05: з vApplicationTickHook() (ISR тіку; без API ядра) */
void OsScenario_Start(void);
void AppRtos_TickExtra(void);

#endif /* APP_RTOS_H */
