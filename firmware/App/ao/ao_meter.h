/**
  ******************************************************************************
  * @file    ao_meter.h
  * @brief   ЛР5: час очікування ресурсу в клієнті — від запиту до відповіді.
  *
  *          Поле структури AO-клієнта: AoMeter_start() перед QACTIVE_POST запиту,
  *          AoMeter_stop() в обробнику BUS_DONE / FLASH_DONE. Порівнюється з
  *          очікуванням м'ютексів mI2c / mSpi у ЛР4 (методичка ЛР5 §8.1).
  *
  *          I03: підсумок (кількість, avg, max) завжди — у DIAG name=i2cbus / flash у STATS.
  *          Пари EVT <req> / <done> на кожен запит — лише у збірці SL_WAIT_EVT=1
  *          (EXTRA_DEFS="-DSL_WAIT_EVT=1"): у S3 це сотні рядків за секунду (MPU кожні 20 мс,
  *          сторінки кадру у Flash), тож у звичайних прогонах UART ними не навантажуємо — так само,
  *          як вимірювальна збірка lab4 рахує очікування mI2c без рядка на кожне взяття м'ютекса.
  *          Обробка: python scripts/parse_uart_logs.py <лог> --pair bus_req:bus_done.
  *          Клієнти, чиї запити можуть перекриватися в часі, мають різні імена пар.
  ******************************************************************************
  */
#ifndef AO_METER_H
#define AO_METER_H

#include <stdint.h>

#include "platform.h"

#ifndef SL_WAIT_EVT
#define SL_WAIT_EVT  0
#endif

#if SL_WAIT_EVT
#include "ao_log.h"
#include "evt.h"
#include "perf.h"
#endif

typedef struct
{
    uint32_t t0;        /* такти DWT у момент запиту */
    uint32_t t1;        /* такти DWT у момент відповіді */
    uint32_t last_us;
    uint32_t max_us;
    uint32_t count;
    uint64_t sum_us;    /* середнє = sum_us / count */
} ao_meter_t;

static inline void AoMeter_start(ao_meter_t *m)
{
    m->t0 = Platform_Cycles();
}

static inline void AoMeter_stop(ao_meter_t *m)
{
    uint32_t us;

    m->t1 = Platform_Cycles();
    us = Platform_CyclesToUs(m->t1 - m->t0);
    m->last_us = us;
    if (us > m->max_us)
    {
        m->max_us = us;
    }
    m->sum_us += us;
    m->count++;
}

/* I03: пара «EVT t_us=<запит> name=<req>», «EVT t_us=<відповідь> name=<done>» для --pair.
 * Викликати після AoMeter_stop() поза критичною ділянкою (рядок форматується й іде до Console);
 * мітки часу — з t0 / t1, тож момент друку на результат не впливає. Без SL_WAIT_EVT — нічого. */
static inline void AoMeter_logPair(ao_meter_t const *m, char const *req, char const *done)
{
#if SL_WAIT_EVT
    (void)AoLogEvt(Perf_CyclesStampToUs64(m->t0), req, EVT_NOARG);
    (void)AoLogEvt(Perf_CyclesStampToUs64(m->t1), done, EVT_NOARG);
#else
    (void)m;
    (void)req;
    (void)done;
#endif
}

#endif /* AO_METER_H */
