/**
  ******************************************************************************
  * @file    log_sink.c
  * @brief   ЛР5 (H02): тимчасова заміна AO Console (див. log_sink.h).
  ******************************************************************************
  */
#include "log_sink.h"

#include <stdio.h>

#include "ao_events.h"

static QActive l_sink;
QActive * const AO_Console = &l_sink;

static QState LogSink_initial(QActive *me, void const *par);
static QState LogSink_active(QActive *me, QEvt const *e);

void LogSink_ctor(void)
{
    QActive_ctor(&l_sink, Q_STATE_CAST(&LogSink_initial));
}

static QState LogSink_initial(QActive *me, void const *par)
{
    Q_UNUSED_PAR(me);
    Q_UNUSED_PAR(par);
    return Q_TRAN(&LogSink_active);
}

static QState LogSink_active(QActive *me, QEvt const *e)
{
    Q_UNUSED_PAR(me);
    switch (e->sig)
    {
        case LOG_LINE_SIG:
            (void)printf("%s", Q_EVT_CAST(LogLineEvt)->text);
            return Q_HANDLED();
        default:
            return Q_SUPER(&QHsm_top);
    }
}
