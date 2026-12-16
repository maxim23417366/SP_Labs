/**
  ******************************************************************************
  * @file    app_tasks.h
  * @brief   ЛР3 (I02): runtime-задачі SmartLock у Super Loop (docs/tasks.md);
  *          ЛР4 (K03): ті самі задачі як проходи для задач FreeRTOS.
  *
  *          Порядок у таблиці (імена ЛР4, docs/rtos-design.md §2):
  *            fsm → buttons → security → env → camera → storage → cmd → logger
  *          Super Loop викликає їх у цьому порядку (Sched_RunOnce), прошивка —
  *          кожну зі свого циклу в Core/Src/app_rtos.c.
  ******************************************************************************
  */
#ifndef APP_TASKS_H
#define APP_TASKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "perf.h"

/* Час, черга подій FSM і таблиця задач. Нічого не друкує. */
void AppTasks_Init(void);

/* Один прохід задачі з обліком у таблиці sched (Sched_RunTask): STAT / JITTER / POLL,
 * CPU Load. true — була корисна робота. До AppTasks_Init() повертають false. ЛР5 (K06):
 * лишились проходи, які виконують AO (Buttons, Security); решту рядків таблиці (fsm, env,
 * camera, storage, cmd, logger) тримаємо лише заради формату STATS ЛР3–ЛР4.
 *   Buttons  B1 і 4 кнопки коду */
bool AppTasks_ButtonsPass(void);
/* ЛР5 (H04): наступний фоновий рядок (колишня logger) без "\r\n" — для AO Console. false — немає */
bool AppTasks_LogNextLine(char *out, size_t size);

/* Security за фронтом EXTI між кроками сітки 20 мс (ЛР4, C3): забирає фронти PIR / MPU_INT і
 * ставить MOTION, але НЕ читає MPU-6050 і не рахує антидребезг геркона — вони лишаються на
 * сітці AppTasks_SecurityAoPass(). Статистика та сама (STAT name=security, джитер не рахується). */
bool AppTasks_SecurityEdgePass(void);

/* ЛР5 (K04): прохід AO Security на TICK — геркон і PIR; mpu_check — чи можна зараз запитати MPU-6050
 * (AO не чекає попередню відповідь шини). *mpu_due — читати MPU (подією до I2cBus). */
bool AppTasks_SecurityAoPass(bool mpu_check, bool *mpu_due);

/* Найближчий дедлайн кнопок (антидребезг, тайм-аут коду), мс; 0 — дедлайнів немає (AO Buttons) */
uint32_t AppTasks_ButtonsNextDueMs(uint32_t now_ms);

/* I06: рядки STACK і HEAP (docs/metrics-spec.md §3.6) — запам'ятовує надруковані
 * значення; далі фон Console (AppTasks_LogNextLine) друкує нову пару лише тоді, коли максимум зріс. */
void AppTasks_PrintMem(void);

/* I04: затримки «фронт в EXTI → задача забрала подію» (STAT name=*_lat у STATS) */
int                   AppTasks_LatencyCount(void);
const perf_latency_t *AppTasks_Latency(int idx);
void                  AppTasks_ResetLatency(void);

#endif /* APP_TASKS_H */
