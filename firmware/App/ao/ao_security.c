/**
  ******************************************************************************
  * @file    ao_security.c
  * @brief   ЛР5 (K04): AO Security (див. ao_security.h).
  ******************************************************************************
  */
#include "ao_security.h"

#include "ao_events.h"
#include "ao_i2cbus.h"
#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "mpu6050.h"
#include "platform.h"
#include "sl_security.h"
#include "smartlock_hooks.h"

_Static_assert((TBD_SECURITY_PERIOD_MS * 1000U) == TBD_PERIOD_SECURITY_US, "період security — той самий, що в ЛР3–ЛР4");
_Static_assert(MPU6050_SAMPLE_LEN <= BUS_RD_MAX, "зразок MPU-6050 не вміщається в BUS_DONE");

typedef struct
{
    QActive  super;
    QTimeEvt tick;   /* SEC_TICK: період 20 мс */
    QTimeEvt sample; /* QP_SAMPLE_TICK: лише збірка сценарію 33 B (QP_SCN_LOCK_WORK_MS) */
    uint16_t tag;    /* tag запиту в польоті */
    uint8_t  busy_ticks;   /* TICK у reading: відповіді шини немає надто довго — зразок втрачено */
    bool     timed_out;    /* помилку MPU вже зараховано; чекаємо BUS_DONE лише щоб звільнити шину */
} Security;

/* Скільки TICK чекати BUS_DONE, перш ніж зарахувати помилку MPU: обмін ≈ 1,6 мс, обірваний — до 10 мс
 * (BOARD_I2C_TIMEOUT_MS) < 3 × 20 мс. Після цього Security лишається в reading і нового запиту не шле,
 * доки не прийде BUS_DONE на старий: у черзі I2cBus від Security не більше одного запиту
 * (docs/qp-owners.md, «клієнт тримає не більше одного запиту»), навіть коли I2cBus довго зайнята */
#define TBD_SECURITY_BUS_TICKS  3U

static Security l_security;
QActive * const AO_Security = &l_security.super;

static security_stats_t s_stats;   /* вимірювальні: пише лише Security (AoMeter — не volatile) */

static QState Security_initial(Security * const me, void const * const par);
static QState Security_security(Security * const me, QEvt const * const e);

/* Сценарій 9.3.3 B (H06, збірка QP-33-lock-30ms): Security кожні QP_SCN_SAMPLE_MS шле Lock подію
 * QP_SAMPLE, на якій Lock працює QP_SCN_LOCK_WORK_MS без блокування. 0 — вимкнено */
#ifndef QP_SCN_LOCK_WORK_MS
#define QP_SCN_LOCK_WORK_MS  0U
#endif
#define QP_SCN_SAMPLE_MS     100U
static QEvt const l_sampleEvt = QEVT_INITIALIZER(QP_SAMPLE_SIG);
static QState Security_idle(Security * const me, QEvt const * const e);
static QState Security_reading(Security * const me, QEvt const * const e);

void Security_ctor(void)
{
    Security * const me = &l_security;

    QActive_ctor(&me->super, Q_STATE_CAST(&Security_initial));
    QTimeEvt_ctorX(&me->tick, &me->super, SEC_TICK_SIG, 0U);
    QTimeEvt_ctorX(&me->sample, &me->super, QP_SAMPLE_TICK_SIG, 0U);
    me->tag = 0U;
    s_stats = (security_stats_t){ 0U };
}

void Security_Stats(security_stats_t *out)
{
    *out = s_stats;
}

static void mpu_request(Security * const me)
{
    me->tag++;
    s_stats.bus_requests++;
    AoMeter_start(&s_stats.bus_wait);
    I2cBus_postRead(&me->super, me->tag, app_devices.mpu.addr7, MPU6050_REG_ACCEL_XOUT_H, MPU6050_SAMPLE_LEN);
}

static QState Security_initial(Security * const me, void const * const par)
{
    Q_UNUSED_PAR(par);
    QActive_subscribe(&me->super, SERVO_MOVED_SIG);
    QTimeEvt_armX(&me->tick, MS(TBD_SECURITY_PERIOD_MS), MS(TBD_SECURITY_PERIOD_MS));
    if (QP_SCN_LOCK_WORK_MS != 0U)
    {
        QTimeEvt_armX(&me->sample, MS(QP_SCN_SAMPLE_MS), MS(QP_SCN_SAMPLE_MS));
    }
    return Q_TRAN(&Security_idle);
}

/* Спільне для обох станів: фронт PIR між кроками сітки і рух засувки */
static QState Security_security(Security * const me, QEvt const * const e)
{
    (void)me;
    switch (e->sig)
    {
        case QP_SAMPLE_TICK_SIG:   /* лише збірка 33 B */
        {
            /* Із запасом черги Lock: подія тестова, службовим подіям Lock місце лишається */
            (void)QACTIVE_POST_X(AO_Lock, &l_sampleEvt, 2U, &me->super);
            return Q_HANDLED();
        }
        case PIR_EDGE_SIG:
        {
            SmartLock_IrqEdgeTaken(SL_IRQ_EDGE_SECURITY);   /* до проходу: новий фронт — нове пробудження */
            (void)AppTasks_SecurityEdgePass();   /* лише PIR → MOTION, без I2C (ЛР4, K03 C3) */
            return Q_HANDLED();
        }
        case SERVO_MOVED_SIG:
        {
            SmartLock_ServoMoved(Platform_Millis());   /* дані sl_security — лише в цьому AO */
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&QHsm_top);
}

static QState Security_idle(Security * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case SEC_TICK_SIG:
        {
            bool due = false;

            (void)AppTasks_SecurityAoPass(true, &due);
            if (due)
            {
                mpu_request(me);
                return Q_TRAN(&Security_reading);
            }
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Security_security);
}

/* Чекаємо BUS_DONE: геркон і PIR не чекають шини */
static QState Security_reading(Security * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            me->busy_ticks = 0U;
            me->timed_out = false;
            return Q_HANDLED();
        }
        case SEC_TICK_SIG:
        {
            bool due = false;

            s_stats.tick_busy++;
            (void)AppTasks_SecurityAoPass(false, &due);
            if (!me->timed_out && (++me->busy_ticks >= TBD_SECURITY_BUS_TICKS))
            {
                mpu6050_raw_t raw = { 0 };

                s_stats.bus_errors++;
                me->timed_out = true;   /* зразок втрачено; запит ще в черзі I2cBus — другого не шлемо */
                SlSecurity_MpuSample(Platform_Millis(), DEV_ERR_TIMEOUT, &raw);
            }
            return Q_HANDLED();
        }
        case BUS_DONE_SIG:
        {
            BusDoneEvt const * const d = Q_EVT_CAST(BusDoneEvt);
            mpu6050_raw_t raw = { 0 };

            if (d->tag != me->tag)
            {
                return Q_HANDLED();   /* не на наш запит */
            }
            AoMeter_stop(&s_stats.bus_wait);
            if (me->timed_out)
            {
                return Q_TRAN(&Security_idle);   /* запізнілий зразок не беремо: помилку вже зараховано */
            }
            if ((d->st == DEV_OK) && (d->len == MPU6050_SAMPLE_LEN))
            {
                mpu6050_parse(d->data, &raw);
                SlSecurity_MpuSample(Platform_Millis(), DEV_OK, &raw);
            }
            else
            {
                s_stats.bus_errors++;
                SlSecurity_MpuSample(Platform_Millis(), (d->st == DEV_OK) ? DEV_ERR_BUS : d->st, &raw);
            }
            return Q_TRAN(&Security_idle);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Security_security);
}
