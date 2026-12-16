/**
  ******************************************************************************
  * @file    ao_security.h
  * @brief   ЛР5 (K04): AO Security — PIR, геркон і MPU-6050 замість задачі security ЛР4
  *          (docs/qp-design.md §2, пріоритет 7). Клієнт AO I2cBus: MPU-6050 читається
  *          подією BUS_REQ, а не через м'ютекс mI2c.
  *
  *          Логіка — sl_security.c ЛР3–ЛР4 (антидребезг геркона, вікно після руху серво,
  *          інтервал PIR, метрика TAMPER), тими самими вимірами (JITTER і STAT security,
  *          пари pir_trig → pir_handled, mpu_int → mpu_handled). Змінилось виконання:
  *            SEC_TICK    — періодична часова подія 20 мс (замість vTaskDelayUntil);
  *                          геркон і PIR — у кроці, MPU-6050 — BUS_REQ (14 байтів з 0x3B);
  *            BUS_DONE    — зразок MPU-6050 → метрика TAMPER;
  *            PIR_EDGE    — подія з EXTI PIR / MPU_INT: лише PIR → MOTION між кроками сітки;
  *            SERVO_MOVED — Lock рушив засувку (публікація): геркон на час руху не вірить рівню.
  *          Стани: idle (між кроками), reading (BUS_REQ у польоті: наступний TICK читає лише
  *          геркон і PIR, другий запит до шини не шле — клієнт тримає не більше одного запиту;
  *          без відповіді 3 TICK — помилка MPU, але Security чекає BUS_DONE далі в reading);
  *          servicing (K06) — раз на TBD_MPU_RETRY_MS нагляд за MPU-6050 і шиною I2C, як
  *          App_SensorService ЛР3–ЛР4: PWR_MGMT_1 (MPU,FAULT) або повторна ініціалізація з
  *          детектором руху (MPU,RECOVER), рядок I2C,RECOVER — по одному запиту до I2cBus.
  ******************************************************************************
  */
#ifndef AO_SECURITY_H
#define AO_SECURITY_H

#include <stdint.h>

#include "ao.h"
#include "ao_meter.h"

typedef struct
{
    uint32_t bus_requests;   /* BUS_REQ до I2cBus */
    uint32_t bus_errors;     /* BUS_DONE з помилкою */
    uint32_t tick_busy;      /* TICK, коли відповідь шини ще не прийшла */
    ao_meter_t bus_wait;     /* BUS_REQ → BUS_DONE (порівнюється з очікуванням mI2c у ЛР4) */
} security_stats_t;

#ifndef TBD_SECURITY_PERIOD_MS
#define TBD_SECURITY_PERIOD_MS  20U   /* = TBD_PERIOD_SECURITY_US ЛР3–ЛР4 */
#endif

void Security_ctor(void);
void Security_Stats(security_stats_t *out);

#endif /* AO_SECURITY_H */
