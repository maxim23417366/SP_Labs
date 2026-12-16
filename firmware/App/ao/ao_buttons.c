/**
  ******************************************************************************
  * @file    ao_buttons.c
  * @brief   ЛР5 (K04): AO Buttons (див. ao_buttons.h).
  ******************************************************************************
  */
#include "ao_buttons.h"

#include "ao_events.h"   /* MS_MIN: часова подія спрацьовує через N−1…N тіків — +1 тік, не раніше заданого */
#include "app_tasks.h"
#include "smartlock_hooks.h"
#include "platform.h"

typedef struct
{
    QActive  super;
    QTimeEvt timeout;   /* BTN_TIMEOUT: найближчий дедлайн sl_buttons */
    uint32_t due_ms;    /* через скільки мс дедлайн; 0 — перший прохід на наступному тіку */
} Buttons;

static Buttons l_buttons;
QActive * const AO_Buttons = &l_buttons.super;

static volatile buttons_stats_t s_stats;   /* вимірювальні: пише лише Buttons */

static QState Buttons_initial(Buttons * const me, void const * const par);
static QState Buttons_buttons(Buttons * const me, QEvt const * const e);
static QState Buttons_idle(Buttons * const me, QEvt const * const e);
static QState Buttons_debouncing(Buttons * const me, QEvt const * const e);

void Buttons_ctor(void)
{
    Buttons * const me = &l_buttons;

    QActive_ctor(&me->super, Q_STATE_CAST(&Buttons_initial));
    QTimeEvt_ctorX(&me->timeout, &me->super, BTN_TIMEOUT_SIG, 0U);
    me->due_ms = 0U;
    s_stats = (buttons_stats_t){ 0U };
}

void Buttons_Stats(buttons_stats_t *out)
{
    *out = s_stats;
}

/* Прохід sl_buttons і наступний дедлайн. true — дедлайн є (debouncing взведе BTN_TIMEOUT) */
static bool pass(Buttons * const me)
{
    s_stats.passes++;
    (void)AppTasks_ButtonsPass();
    me->due_ms = AppTasks_ButtonsNextDueMs(Platform_Millis());
    return me->due_ms != 0U;
}

static QState Buttons_initial(Buttons * const me, void const * const par)
{
    Q_UNUSED_PAR(par);
    /* Перший прохід (вихідні рівні кнопок) — на першому тіку після старту ядра, як перший
     * прохід задачі buttons ЛР4 */
    me->due_ms = 0U;
    return Q_TRAN(&Buttons_debouncing);
}

static QState Buttons_buttons(Buttons * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case BTN_EDGE_SIG:   /* фронт з EXTI: у будь-якому стані — прохід */
        {
            SmartLock_IrqEdgeTaken(SL_IRQ_EDGE_BUTTONS);   /* до проходу: новий фронт — нове пробудження */
            return pass(me) ? Q_TRAN(&Buttons_debouncing) : Q_TRAN(&Buttons_idle);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&QHsm_top);
}

static QState Buttons_idle(Buttons * const me, QEvt const * const e)
{
    (void)me;
    switch (e->sig)
    {
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Buttons_buttons);
}

static QState Buttons_debouncing(Buttons * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            QTimeEvt_armX(&me->timeout, (me->due_ms == 0U) ? 1U : MS_MIN(me->due_ms), 0U);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->timeout);
            return Q_HANDLED();
        }
        case BTN_TIMEOUT_SIG:
        {
            s_stats.timeouts++;
            return pass(me) ? Q_TRAN(&Buttons_debouncing) : Q_TRAN(&Buttons_idle);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Buttons_buttons);
}
