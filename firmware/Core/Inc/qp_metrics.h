/**
  ******************************************************************************
  * @file    qp_metrics.h
  * @brief   ЛР5 (I02): метрики QP, яких не було в ЛР4 (методичка ЛР5 §8.4) — найбільша
  *          заповненість черги кожного AO, мінімальний запас пулів подій і черг відкладених
  *          подій, втрачені рядки логу й записи журналу. Друк — команда QSTAT (cmd.c).
  *
  *          Реєстрація (bsp.c): BSP_traceAo() одразу після QActive_start(), BSP_tracePool() одразу
  *          після кожного QF_poolInit() у тому самому порядку. Черги відкладених подій реєструє
  *          їхній AO через BSP_traceDefer() (оголошено в ao.h — AO не бачать цей заголовок).
  ******************************************************************************
  */
#ifndef QP_METRICS_H
#define QP_METRICS_H

#include "qpc.h"

#include <stdint.h>

/* Після QActive_start(): черга AO потрапляє в QSTAT (рядок QUEUE <ім'я задачі>) */
void BSP_traceAo(QActive const * const ao);

/* Після QF_poolInit(): кількість блоків пулу (QF не віддає її через публічний API) */
void BSP_tracePool(uint_fast16_t const nBlocks);

/* З traceQUEUE_RECEIVE (FreeRTOSConfig.h), усередині критичної секції queue.c:
 * waiting — кількість елементів разом із тим, який зараз забирають */
void QpMetrics_QueueRx(void const *q, unsigned long waiting);

#endif /* QP_METRICS_H */
