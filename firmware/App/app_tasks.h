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
 * CPU Load. true — була корисна робота (цикл ОС тоді може не чекати). Кожну функцію
 * викликає лише її задача. До AppTasks_Init() повертають false.
 *   Fsm      події з черги, відлік EXIT_DELAY, тайм-аути фото
 *   Buttons  B1 і 4 кнопки коду
 *   Security PIR, геркон, MPU-6050
 *   Env      DHT11 + BMP180
 *   Camera   кадр охоронної події
 *   Storage  одна порція журналу
 *   Cmd      до UART_RX_PER_PASS символів UART: команди ЛР3 / ЛР2
 *   Logger   LOAD, EVT, піки STACK / HEAP, CAM EXPORT */
bool AppTasks_FsmPass(void);
bool AppTasks_ButtonsPass(void);
bool AppTasks_SecurityPass(void);
bool AppTasks_EnvPass(void);
void AppTasks_SensorServicePass(void);   /* ЛР5 (H05): лише нагляд за MPU-6050 і I2C, без DHT11 / BMP180 */
bool AppTasks_CameraPass(void);
bool AppTasks_StoragePass(void);
bool AppTasks_CmdPass(void);
bool AppTasks_LoggerPass(void);
/* ЛР5 (H04): наступний фоновий рядок (колишня logger) без "\r\n" — для AO Console. false — немає */
bool AppTasks_LogNextLine(char *out, size_t size);

/* Security за фронтом EXTI між кроками сітки 20 мс (ЛР4, C3): забирає фронти PIR / MPU_INT і
 * ставить MOTION, але НЕ читає MPU-6050 і не рахує антидребезг геркона — вони лишаються на
 * сітці AppTasks_SecurityPass(). Статистика та сама (STAT name=security, джитер не рахується). */
bool AppTasks_SecurityEdgePass(void);

/* ЛР5 (K04): прохід AO Security на TICK — геркон і PIR; mpu_check — чи можна зараз запитати MPU-6050
 * (AO не чекає попередню відповідь шини). *mpu_due — читати MPU (подією до I2cBus). */
bool AppTasks_SecurityAoPass(bool mpu_check, bool *mpu_due);

/* ---- рішення про пробудження задач ОС ----------------------------------------------------
 * Тут, а не в Core/Src/app_rtos.c, щоб їх перевіряли хостові тести; app_rtos.c лише виконує. */

/* Через скільки мс задача fsm мусить прокинутись без сповіщення: залишок EXIT_DELAY, найближчий
 * дедлайн sl_camera_link, інакше TBD_FSM_POLL_MS. Не менше 1. */
uint32_t AppTasks_FsmWaitMs(uint32_t now_ms);

/* K04: через скільки мс задача camera мусить прокинутись без сповіщення: TBD_CAMERA_RETRY_MS,
 * поки є прийнятий, але не оброблений запит (кадр відкладено, бо буфер зайнятий командою
 * CAM … або експортом), інакше довгий страхувальний запас TBD_CAMERA_IDLE_MS. Не менше 1. */
uint32_t AppTasks_CameraWaitMs(void);

/* Залишок відліку EXIT_DELAY, мс (0 — відліку немає): для таймера FSM в app_rtos.c */
uint32_t AppTasks_ExitDelayRemainingMs(uint32_t now_ms);

/* Найближчий дедлайн кнопок (антидребезг, тайм-аут коду), мс; 0 — дедлайнів немає */
uint32_t AppTasks_ButtonsNextDueMs(uint32_t now_ms);

/* У журналі є записи, які storage ще не забрала (і вікно зйомки закрите, capture_gate.h) */
bool AppTasks_StoragePending(void);

/* Період без «боргу» для задач ОС: next — момент наступного запуску в одиницях
 * лічильника, який передає викликач (мс або тіки ОС). */
typedef struct
{
    uint32_t next;
    uint32_t period;
} app_period_t;

void     AppPeriod_Init(app_period_t *p, uint32_t now, uint32_t period);   /* next = now + period */

/* Скільки чекати до next; якщо момент настав — min_wait (0 — не чекати, 1 — віддати
 * процесор нижчим задачам після затяжного проходу). */
uint32_t AppPeriod_Wait(const app_period_t *p, uint32_t now, uint32_t min_wait);

/* true — час запуску настав (допускається на early раніше: розбіжність джерел часу).
 * Зсуває next на період, а якщо пропущено кілька періодів — на period від now. */
bool     AppPeriod_Due(app_period_t *p, uint32_t now, uint32_t early);

/* I06: рядки STACK і HEAP (docs/metrics-spec.md §3.6) — запам'ятовує надруковані
 * значення; далі logger друкує нову пару лише тоді, коли максимум зріс. */
void AppTasks_PrintMem(void);

/* I04: затримки «фронт в EXTI → задача забрала подію» (STAT name=*_lat у STATS) */
int                   AppTasks_LatencyCount(void);
const perf_latency_t *AppTasks_Latency(int idx);
void                  AppTasks_ResetLatency(void);

#endif /* APP_TASKS_H */
