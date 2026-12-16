/**
  ******************************************************************************
  * @file    smartlock_hooks.h
  * @brief   ЛР3 (I02/I10): точки підключення прикладної логіки до Super Loop.
  *
  *          Каркас циклу (sched.c, app_tasks.c) — Непорожній; логіка всередині
  *          задач — власники карток. Кожна функція має СЛАБКУ реалізацію за
  *          замовчуванням (smartlock_hooks_weak.c). Модуль, що визначає функцію з
  *          тим самим ім'ям, автоматично її замінює — без правок циклу:
  *
  *            SmartLock_FsmStep        — K02–K05 (Коваль): FSM, EXIT_DELAY, LOCK
  *            SmartLock_ButtonsPoll    — K03/K04 (Коваль): B1, код з 4 кнопок, антидребезг
  *            SmartLock_SecurityPoll   — K05 (Коваль): PIR, MPU-6050, геркон
  *            SmartLock_EnvPoll        — K06 (Коваль): DHT11/BMP180, ENV_WARNING
  *            SmartLock_StoragePoll    — K07/H09: черга записів журналу W25Q64
  *            SmartLock_CameraPoll     — I09 (Непорожній): кадр охоронної події (camera.c)
  *            SmartLock_PrintDiag      — I10 (Непорожній): лічильники модулів у STATS (sl_diag.c)
  *
  *          Правила для всіх: функція не чекає (без HAL_Delay і очікувань у
  *          циклі), повертає true, якщо виконала корисну роботу, і викликається
  *          лише з головного циклу.
  *
  *          Зв'язок модулів з FSM — лише через чергу подій (event_queue.h):
  *          buttons / security / env викликають SmartLock_PostEvent(), FSM у
  *          SmartLock_FsmStep() забирає події SmartLock_TakeEvent(). Прямих
  *          викликів FSM з інших модулів немає.
  ******************************************************************************
  */
#ifndef SMARTLOCK_HOOKS_H
#define SMARTLOCK_HOOKS_H

#include <stdbool.h>
#include <stdint.h>

/* Кожен прохід циклу. now_ms — Platform_Millis(). Забирає події з черги
 * SmartLock_TakeEvent() (event_queue.h) і змінює стан. */
bool SmartLock_FsmStep(uint32_t now_ms);

/* Super Loop: кожен прохід; FreeRTOS: за фронтом EXTI і за таймером антидребезгу
 * (SmartLock_ButtonsNextDueMs, sl_buttons.h). b1_edge — був фронт USER B1 (мітки часу
 * з EXTI, I04). Сирий рівень входів — Platform_ReadInputs(). */
bool SmartLock_ButtonsPoll(uint32_t now_ms, bool b1_edge);

/* Раз на TBD_PERIOD_SECURITY_US. pir_edge / mpu_edge — фронти з EXTI (з I04). */
bool SmartLock_SecurityPoll(uint32_t now_ms, bool pir_edge, bool mpu_edge);

/* ЛР4 (K03): пробудження security від EXTI між кроками сітки 20 мс. Лише фронти PIR / MPU_INT
 * у події: без читання MPU-6050 по I2C і без антидребезгу геркона — вони лишаються на сітці
 * SmartLock_SecurityPoll(), щоб шум на лінії PIR не міг ні зайняти шину, ні змінити інтервал
 * вибірок TAMPER (FR-06). Слабка: MOTION за фронтом PIR. */
bool SmartLock_SecurityEdgePoll(uint32_t now_ms, bool pir_edge, bool mpu_edge);

/* ЛР4 (K03, FR-13): FSM щойно дала команду серво (LOCK / UNLOCK). Security на
 * TBD_DOOR_SERVO_HOLD_MS не підтверджує зміну геркона: засувка штовхає двері. Викликає задача
 * fsm, читає задача security — лише запис часу. Слабка — нічого. */
void SmartLock_ServoMoved(uint32_t now_ms);

/* ЛР5 (K04): скільки пробуджень з EXTI не дійшло до AO Buttons / Security (черга AO повна; фронт
 * лишився в кільці). Сильна — bsp.c (BSP_IrqWakeLost), слабка — 0. Для DIAG name=buttons irq_lost. */
uint32_t SmartLock_IrqWakeLost(void);

/* ЛР5 (K04): AO забрав подію-пробудження з EXTI (BTN_EDGE / PIR_EDGE) і зараз пройде кільце
 * фронтів. Поки подія чекає в черзі, нові фронти з EXTI нову не ставлять (брязкіт контакту не
 * заповнює чергу AO — фронти й так у кільці). Сильна — bsp.c, слабка — нічого. */
#define SL_IRQ_EDGE_BUTTONS   0U
#define SL_IRQ_EDGE_SECURITY  1U
void SmartLock_IrqEdgeTaken(uint8_t which);

/* Раз на TBD_PERIOD_ENV_US */
bool SmartLock_EnvPoll(uint32_t now_ms);

/* Кожен прохід: одна порція роботи з чергою журналу */
bool SmartLock_StoragePoll(uint32_t now_ms);

/* I09: кожен прохід — запит кадру від FSM (захоплення + запис у W25Q64), якщо є */
bool SmartLock_CameraPoll(uint32_t now_ms);

/* ЛР4 (K04): true — запит кадру прийнято, а проходу camera ще не було (або кадр відкладено, бо
 * буфер зайнятий командою CAM …). Від цього залежить, чи задача camera спить довго, чи
 * повторює спробу (AppTasks_CameraWaitMs). Слабка — false. */
bool SmartLock_CameraPending(void);

/* I10: не задача, а частина STATS (stats.c) — рядки «DIAG name=<модуль> …» з
 * лічильниками діагностики модулів sl_* і камери. Слабка версія (без модулів)
 * друкує «DIAG name=modules present=0». */
void SmartLock_PrintDiag(void);

#endif /* SMARTLOCK_HOOKS_H */
