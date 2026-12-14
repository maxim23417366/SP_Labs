/**
  ******************************************************************************
  * @file    qp_probe.c
  * @brief   ЛР5 (K02): тестовий активний об'єкт QpProbe — перевірка, що QP/C працює
  *          поверх FreeRTOS: задача AO з іменем, черга, періодична часова подія з хука тіку.
  *
  *          Один стан active: entry запускає періодичну PROBE_TICK кожні
  *          TBD_QP_PROBE_PERIOD_MS, exit зупиняє. На кожну PROBE_TICK — лише лічильник і
  *          фактичний інтервал за DWT (вимірювальні лічильники, методичка §4.1 п. 4).
  *          Перевірка на платі: TASKS показує задачу QpProbe з ненульовим часом CPU поруч з IDLE
  *          (AO виконується лише на часову подію). Без UART: друк належить Console (H04).
  *          Тимчасовий: K05 прибирає його разом з AO_PRIO_PROBE (ao.h).
  ******************************************************************************
  */
#include "qp_probe.h"
#include "ao.h"
#include "perf.h"

#include <stdint.h>

#define TBD_QP_PROBE_PERIOD_MS  1000U   /* перевірочний період; вимоги PRD немає */

typedef struct
{
    QActive  super;     /* базова частина AO: завжди перше поле */
    QTimeEvt tick;      /* періодична PROBE_TICK */
    uint32_t last_cyc;  /* DWT на попередній PROBE_TICK */
    uint8_t  have_last; /* last_cyc уже взято (DWT може бути й 0) */
} QpProbe;

static QpProbe l_probe;
QActive * const AO_QpProbe = &l_probe.super;

/* Вимірювальні лічильники: пише лише QpProbe, читають налагоджувач і (за потреби) Console */
static volatile qp_probe_stats_t s_stats;

static QState QpProbe_initial(QpProbe * const me, void const * const par);
static QState QpProbe_active(QpProbe * const me, QEvt const * const e);

void QpProbe_ctor(void)
{
    QpProbe * const me = &l_probe;
    QActive_ctor(&me->super, Q_STATE_CAST(&QpProbe_initial));
    QTimeEvt_ctorX(&me->tick, &me->super, PROBE_TICK_SIG, 0U);
    me->last_cyc  = 0U;
    me->have_last = 0U;
    s_stats.ticks         = 0U;
    s_stats.period_min_us = UINT32_MAX;
    s_stats.period_max_us = 0U;
}

qp_probe_stats_t QpProbe_Stats(void)
{
    qp_probe_stats_t copy;

    copy.ticks         = s_stats.ticks;
    copy.period_min_us = s_stats.period_min_us;
    copy.period_max_us = s_stats.period_max_us;
    return copy;
}

static QState QpProbe_initial(QpProbe * const me, void const * const par)
{
    Q_UNUSED_PAR(par);
    (void)me;
    return Q_TRAN(&QpProbe_active);
}

static QState QpProbe_active(QpProbe * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            QTimeEvt_armX(&me->tick, MS(TBD_QP_PROBE_PERIOD_MS), MS(TBD_QP_PROBE_PERIOD_MS));
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->tick);
            return Q_HANDLED();
        }
        case PROBE_TICK_SIG:
        {
            uint32_t const now = Perf_Now();

            if (me->have_last != 0U)
            {
                uint32_t const us = Perf_CyclesToUs(now - me->last_cyc);

                if (us < s_stats.period_min_us)
                {
                    s_stats.period_min_us = us;
                }
                if (us > s_stats.period_max_us)
                {
                    s_stats.period_max_us = us;
                }
            }
            me->last_cyc  = now;
            me->have_last = 1U;
            s_stats.ticks++;
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&QHsm_top);
}
