/**
  ******************************************************************************
  * @file    ao_meter.h
  * @brief   ЛР5: час очікування ресурсу в клієнті — від запиту до відповіді.
  *
  *          Поле структури AO-клієнта: AoMeter_start() перед QACTIVE_POST запиту,
  *          AoMeter_stop() в обробнику BUS_DONE / FLASH_DONE. Порівнюється з
  *          очікуванням м'ютексів mI2c / mSpi у ЛР4.
  ******************************************************************************
  */
#ifndef AO_METER_H
#define AO_METER_H

#include <stdint.h>

#include "platform.h"

typedef struct
{
    uint32_t t0;        /* такти DWT у момент запиту */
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
    uint32_t us = Platform_CyclesToUs(Platform_Cycles() - m->t0);

    m->last_us = us;
    if (us > m->max_us)
    {
        m->max_us = us;
    }
    m->sum_us += us;
    m->count++;
}

#endif /* AO_METER_H */
