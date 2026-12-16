/**
  ******************************************************************************
  * @file    ao_security.c
  * @brief   ЛР5 (K04): AO Security (див. ao_security.h).
  ******************************************************************************
  */
#include "ao_security.h"

#include "ao_events.h"
#include "ao_i2cbus.h"
#include "ao_log.h"
#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "mpu6050.h"
#include "platform.h"
#include "self_test.h"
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

    /* K06: нагляд за MPU-6050 і шиною I2C (App_SensorService ЛР3–ЛР4) — раз на TBD_MPU_RETRY_MS */
    uint32_t sv_last_ms;
    bool     sv_started;
    bool     sv_recover;   /* true — повторна ініціалізація, false — перевірка PWR_MGMT_1 */
    uint8_t  sv_step;      /* крок послідовності в servicing */
    uint8_t  sv_n;         /* кроків у послідовності */
} Security;

/* Крок нагляду: читання одного регістра з очікуваним значенням або запис */
typedef struct
{
    uint8_t reg;
    uint8_t val;
    uint8_t read;   /* 1 — прочитати й порівняти з val */
    uint8_t err;    /* dev_status_t, якщо прочитано не val */
} sv_op_t;

#define SV_OPS_MAX  10U   /* WHO + 3 записи init + перевірка + 5 записів детектора руху */

/* Скільки TICK чекати BUS_DONE, перш ніж зарахувати помилку MPU: обмін ≈ 1,6 мс, обірваний — до 10 мс
 * (BOARD_I2C_TIMEOUT_MS) < 3 × 20 мс. Після цього Security лишається в reading і нового запиту не шле,
 * доки не прийде BUS_DONE на старий: у черзі I2cBus від Security не більше одного запиту
 * (docs/qp-owners.md, «клієнт тримає не більше одного запиту»), навіть коли I2cBus довго зайнята */
#define TBD_SECURITY_BUS_TICKS  3U

static Security l_security;
QActive * const AO_Security = &l_security.super;

static security_stats_t s_stats;   /* вимірювальні: пише лише Security (AoMeter — не volatile) */

/* Нагляд (K06): стан для рядків MPU,FAULT / MPU,RECOVER / I2C,RECOVER — пише лише Security */
static struct
{
    dev_status_t         last_err;     /* остання надрукована помилка відновлення */
    uint32_t             recoveries;   /* успішних повторних ініціалізацій MPU */
    platform_i2c_stats_t i2c;          /* лічильники шини на момент останнього рядка */
    bool                 i2c_down;     /* про невдале відновлення шини вже повідомлено */
} s_sv;
static sv_op_t s_ops[SV_OPS_MAX];

static QState Security_initial(Security * const me, void const * const par);
static QState Security_security(Security * const me, QEvt const * const e);

/* Сценарій 9.3.3 B (H06, збірка QP-33-lock-30ms): Security кожні QP_SCN_SAMPLE_MS шле Lock подію
 * QP_SAMPLE, на якій Lock працює QP_SCN_LOCK_WORK_MS без блокування. 0 — вимкнено */
#ifndef QP_SCN_LOCK_WORK_MS
#define QP_SCN_LOCK_WORK_MS  0U
#endif
#define QP_SCN_SAMPLE_MS     100U
#if (QP_SCN_LOCK_WORK_MS != 0U)
static QEvt const l_sampleEvt = QEVT_INITIALIZER(QP_SAMPLE_SIG);
#endif
static QState Security_idle(Security * const me, QEvt const * const e);
static QState Security_reading(Security * const me, QEvt const * const e);
static QState Security_servicing(Security * const me, QEvt const * const e);

void Security_ctor(void)
{
    Security * const me = &l_security;

    QActive_ctor(&me->super, Q_STATE_CAST(&Security_initial));
    QTimeEvt_ctorX(&me->tick, &me->super, SEC_TICK_SIG, 0U);
    QTimeEvt_ctorX(&me->sample, &me->super, QP_SAMPLE_TICK_SIG, 0U);
    me->tag = 0U;
    me->sv_started = false;
    s_stats = (security_stats_t){ 0U };
    s_sv.last_err = DEV_OK;
    s_sv.recoveries = 0U;
    s_sv.i2c_down = false;
    Platform_I2cStats(&s_sv.i2c);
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

/* ---- K06: нагляд за MPU-6050 і I2C (той самий алгоритм і рядки, що App_SensorService ЛР3–ЛР4,
 * але регістри — подіями через I2cBus, по одному запиту) ----------------------------- */

/* Рядок I2C,RECOVER — на кожне вдале відновлення шини і один раз, коли лінії не піднімаються */
static void i2c_report(void)
{
    platform_i2c_stats_t now;
    bool recovered;
    bool failed;

    Platform_I2cStats(&now);
    recovered = (now.recovered != s_sv.i2c.recovered);
    failed    = (now.failed != s_sv.i2c.failed);
    if (recovered)
    {
        (void)AoLog("I2C,RECOVER,ok,n=%lu,fail=%lu\r\n", (unsigned long)now.recovered,
                    (unsigned long)now.failed);
    }
    else if (failed && !s_sv.i2c_down)
    {
        (void)AoLog("I2C,RECOVER,err=bus,note=lines_low,n=%lu,fail=%lu\r\n",
                    (unsigned long)now.recovered, (unsigned long)now.failed);
    }
    s_sv.i2c_down = failed && !recovered;
    s_sv.i2c = now;
}

static void sv_add(Security * const me, uint8_t reg, uint8_t val, bool read, dev_status_t err)
{
    s_ops[me->sv_n].reg = reg;
    s_ops[me->sv_n].val = val;
    s_ops[me->sv_n].read = read ? 1U : 0U;
    s_ops[me->sv_n].err = (uint8_t)err;
    me->sv_n++;
}

/* Послідовність: mpu6050_check() або mpu6050_recover() (= mpu6050_init() + детектор руху) */
static void sv_plan(Security * const me)
{
    mpu6050_t const * const d = &app_devices.mpu;

    me->sv_n = 0U;
    me->sv_step = 0U;
    me->sv_recover = (app_devices.mpu_status != DEV_OK);
    if (me->sv_recover)
    {
        sv_add(me, MPU6050_REG_WHO_AM_I, MPU6050_WHO_AM_I_VALUE, true, DEV_ERR_ID);
        sv_add(me, MPU6050_REG_PWR_MGMT_1, MPU6050_PWR_CLK_PLL_XGYRO, false, DEV_OK);
        sv_add(me, MPU6050_REG_GYRO_CONFIG, 0x00U, false, DEV_OK);
        sv_add(me, MPU6050_REG_ACCEL_CONFIG, 0x00U, false, DEV_OK);
        sv_add(me, MPU6050_REG_PWR_MGMT_1, MPU6050_PWR_CLK_PLL_XGYRO, true, DEV_ERR_STATE);
        if (d->mot_thr != 0U)
        {
            /* Після скидання чипа INT_ENABLE = 0 — детектор руху (#57) треба записати знову */
            sv_add(me, MPU6050_REG_ACCEL_CONFIG, MPU6050_ACCEL_HPF_5HZ, false, DEV_OK);
            sv_add(me, MPU6050_REG_MOT_THR, d->mot_thr, false, DEV_OK);
            sv_add(me, MPU6050_REG_MOT_DUR, d->mot_dur, false, DEV_OK);
            sv_add(me, MPU6050_REG_INT_PIN_CFG, MPU6050_INT_PIN_LATCH | MPU6050_INT_PIN_RD_CLEAR, false, DEV_OK);
            sv_add(me, MPU6050_REG_INT_ENABLE, MPU6050_INT_MOT, false, DEV_OK);
        }
    }
    else
    {
        /* Після скидання PWR_MGMT_1 = 0x40: будь-що, крім записаного в init, — датчик перезапускався */
        sv_add(me, MPU6050_REG_PWR_MGMT_1, MPU6050_PWR_CLK_PLL_XGYRO, true, DEV_ERR_STATE);
    }
}

static void sv_send(Security * const me)
{
    sv_op_t const * const op = &s_ops[me->sv_step];

    me->tag++;
    if (op->read != 0U)
    {
        I2cBus_postRead(&me->super, me->tag, app_devices.mpu.addr7, op->reg, 1U);
    }
    else
    {
        uint8_t const data[2] = { op->reg, op->val };

        I2cBus_postWrite(&me->super, me->tag, app_devices.mpu.addr7, data, 2U);
    }
}

/* Кінець перевірки чи відновлення: статус MPU і рядок, як у ЛР3–ЛР4 */
static void sv_finish(Security * const me, dev_status_t st)
{
    if (!me->sv_recover)
    {
        if (st != DEV_OK)
        {
            /* Відновлення — на наступному кроці нагляду: SlSecurity хоч раз побачить mpu_status != OK */
            app_devices.mpu_status = st;
            s_sv.last_err = st;
            (void)AoLog("MPU,FAULT,err=%s%s\r\n", SelfTest_ErrorText(st),
                        (st == DEV_ERR_STATE) ? ",note=sensor_reset" : "");
        }
        return;
    }
    app_devices.mpu_status = st;
    if (st == DEV_OK)
    {
        s_sv.recoveries++;
        s_sv.last_err = DEV_OK;
        (void)AoLog("MPU,RECOVER,ok,n=%lu\r\n", (unsigned long)s_sv.recoveries);
    }
    else if (st != s_sv.last_err)
    {
        s_sv.last_err = st;
        (void)AoLog("MPU,RECOVER,err=%s\r\n", SelfTest_ErrorText(st));
    }
}

/* Час нагляду? Тоді рядок I2C і, якщо датчик був на старті, — у servicing */
static bool sv_due(Security * const me)
{
    uint32_t const now = Platform_Millis();

    if (me->sv_started && ((uint32_t)(now - me->sv_last_ms) < TBD_MPU_RETRY_MS))
    {
        return false;
    }
    me->sv_started = true;
    me->sv_last_ms = now;
    i2c_report();
    return app_devices.mpu.bus != NULL;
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
#if (QP_SCN_LOCK_WORK_MS != 0U)
        case QP_SAMPLE_TICK_SIG:   /* лише збірка 33 B */
        {
            /* Із запасом черги Lock: подія тестова, службовим подіям Lock місце лишається */
            (void)QACTIVE_POST_X(AO_Lock, &l_sampleEvt, 2U, &me->super);
            return Q_HANDLED();
        }
#endif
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
            if (sv_due(me))
            {
                return Q_TRAN(&Security_servicing);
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
            /* K06: нагляд — одразу після зразка, у тому самому проміжку між TICK (зразок не пропускається) */
            return sv_due(me) ? Q_TRAN(&Security_servicing) : Q_TRAN(&Security_idle);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Security_security);
}

/* K06: перевірка або відновлення MPU-6050 — по одному запиту до I2cBus; геркон і PIR не чекають */
static QState Security_servicing(Security * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            sv_plan(me);
            sv_send(me);
            return Q_HANDLED();
        }
        case SEC_TICK_SIG:
        {
            bool due = false;

            s_stats.tick_busy++;
            (void)AppTasks_SecurityAoPass(false, &due);
            return Q_HANDLED();
        }
        case BUS_DONE_SIG:
        {
            /* Нагляд не має власного тайм-ауту: I2cBus відповідає завжди (свій тайм-аут HAL, fault).
             * Пізня, але успішна відповідь (шина зайнята камерою) — не збій датчика */
            BusDoneEvt const * const d = Q_EVT_CAST(BusDoneEvt);
            sv_op_t const * const op = &s_ops[me->sv_step];
            dev_status_t st = d->st;

            if (d->tag != me->tag)
            {
                return Q_HANDLED();
            }
            if ((st == DEV_OK) && (op->read != 0U) && ((d->len != 1U) || (d->data[0] != op->val)))
            {
                st = (dev_status_t)op->err;
            }
            if ((st != DEV_OK) || (++me->sv_step >= me->sv_n))
            {
                sv_finish(me, st);
                return Q_TRAN(&Security_idle);
            }
            sv_send(me);
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Security_security);
}
