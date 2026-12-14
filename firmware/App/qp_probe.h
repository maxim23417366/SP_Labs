/**
  ******************************************************************************
  * @file    qp_probe.h
  * @brief   ЛР5 (K02): тестовий AO QpProbe з періодичною часовою подією.
  ******************************************************************************
  */
#ifndef QP_PROBE_H
#define QP_PROBE_H

#include <stdint.h>

/* Вимірювальні лічильники QpProbe (методичка ЛР5 §4.1, п. 4 — виняток) */
typedef struct
{
    uint32_t ticks;           /* скільки PROBE_TICK оброблено */
    uint32_t period_min_us;   /* найкоротший інтервал між PROBE_TICK за DWT (UINT32_MAX — ще не було) */
    uint32_t period_max_us;   /* найдовший інтервал */
} qp_probe_stats_t;

void             QpProbe_ctor(void);
qp_probe_stats_t QpProbe_Stats(void);

#endif /* QP_PROBE_H */
