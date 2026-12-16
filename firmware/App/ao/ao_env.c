/**
  ******************************************************************************
  * @file    ao_env.c
  * @brief   ЛР5: AO Env (див. ao_env.h). Діаграма — docs/statecharts/env.puml.
  ******************************************************************************
  */
#include "ao_env.h"

#include <string.h>

#include "ao_i2cbus.h"
#include "ao_log.h"
#include "ao_meter.h"
#include "ao_storage.h"
#include "app_config.h"
#include "platform.h"
#include "sl_env.h"

Q_DEFINE_THIS_MODULE("ao_env")

#define ENV_OSS  0U   /* якщо bmp180_init() до старту не вдалась — як у app.c */

typedef struct
{
    QActive           super;
    QTimeEvt          tick;
    QTimeEvt          step;
    QTimeEvt          probe;
    const env_port_t *port;

    bmp180_calib_t    calib;
    uint8_t           oss;
    bool              baro_ok;      /* false — BMP180 втрачено: після DHT11 назад у fault */
    uint8_t           baro_fails;   /* циклів поспіль */

    uint16_t          tag;          /* запит до I2cBus, на який чекаємо */
    bool              waiting;
    bool              reading;      /* bmp_*: false — команда, true — читання результату */
    bool              calibrating;  /* fault: ID збігся, читаємо коефіцієнти */
    ao_meter_t        bus_wait;

    bool              window;       /* камера читає кадр */
    bool              tick_pending; /* період настав у вікні */
    bool              dht_waiting;  /* dht: старт зроблено, обмін чекає кінця вікна */
    uint32_t          dht_t0_ms;
    uint8_t           dht_fails;    /* поспіль */
    env_sample_t      sample;       /* що зібрано за цей цикл */
    int32_t           b5;           /* з температури BMP180, потрібне для тиску */

    uint32_t          cycles;
    uint32_t          missed;
    uint32_t          faults;
    uint32_t          deferred;
} Env;

static Env l_env;
QActive * const AO_Env = &l_env.super;

/* Сценарій 9.3.1 A/B (H06): Env тримає м'ютекс шини на все вимірювання BMP180 (температура + тиск,
 * ≈ 12–13 мс, як задача env ЛР4 до виправлення), а не лише на обміни. 0 — звичайна прошивка */
#ifndef QP_SCN_I2C_MUTEX
#define QP_SCN_I2C_MUTEX  0
#endif
static bool l_scnHold;

static void scn_hold(void)
{
    if ((QP_SCN_I2C_MUTEX != 0) && !l_scnHold)
    {
        l_scnHold = QpScn_I2cLock();
    }
}

static void scn_release(void)
{
    if (l_scnHold)
    {
        l_scnHold = false;
        QpScn_I2cUnlock();
    }
}

static QState Env_initial(Env *me, void const *par);
static QState Env_active(Env *me, QEvt const *e);
static QState Env_idle(Env *me, QEvt const *e);
static QState Env_dht(Env *me, QEvt const *e);
static QState Env_bmp_temp(Env *me, QEvt const *e);
static QState Env_bmp_press(Env *me, QEvt const *e);
static QState Env_fault(Env *me, QEvt const *e);

void Env_ctor(const env_port_t *port, const bmp180_t *baro)
{
    Env * const me = &l_env;

    Q_REQUIRE(port != NULL);
    memset(me, 0, sizeof(*me));
    QActive_ctor(&me->super, Q_STATE_CAST(&Env_initial));
    QTimeEvt_ctorX(&me->tick, &me->super, ENV_TICK_SIG, 0U);
    QTimeEvt_ctorX(&me->step, &me->super, ENV_STEP_SIG, 0U);
    QTimeEvt_ctorX(&me->probe, &me->super, ENV_PROBE_SIG, 0U);
    me->port = port;
    me->oss = ENV_OSS;
    if (baro != NULL)
    {
        me->calib = baro->calib;
        me->oss = baro->oss;
        me->baro_ok = true;
    }
}

void Env_stats(env_stats_t *out)
{
    Env const *me = &l_env;

    out->cycles = me->cycles;
    out->missed = me->missed;
    out->faults = me->faults;
    out->deferred = me->deferred;
    out->bus_wait_max_us = me->bus_wait.max_us;
    out->bus_wait_avg_us = (me->bus_wait.count == 0U) ? 0U
                           : (uint32_t)(me->bus_wait.sum_us / me->bus_wait.count);
}

/* ---- запити до I2cBus ---------------------------------------------------------------- */

static void bus_read(Env *me, uint8_t reg, uint8_t len)
{
    me->tag++;
    me->waiting = true;
    AoMeter_start(&me->bus_wait);
    I2cBus_postRead(&me->super, me->tag, BMP180_I2C_ADDR, reg, len);
}

static void bus_convert(Env *me, uint8_t command)
{
    const uint8_t w[2] = { BMP180_REG_CTRL_MEAS, command };

    me->tag++;
    me->waiting = true;
    me->reading = false;
    AoMeter_start(&me->bus_wait);
    I2cBus_postWrite(&me->super, me->tag, BMP180_I2C_ADDR, w, sizeof(w));
}

/* Відповідь на старий запит (стан уже інший) — не наша */
static bool bus_reply(Env *me, BusDoneEvt const *d)
{
    if (!me->waiting || (d->tag != me->tag))
    {
        return false;
    }
    me->waiting = false;
    AoMeter_stop(&me->bus_wait);
    return true;
}

/* ---- цикл вимірювання ------------------------------------------------------------------ */

/* FR-14: запис журналу в будь-якому стані замка, без відповіді */
static bool post_warning(uint32_t mask)
{
    sl_log_rec_t rec = { 0U, Platform_Millis(), mask, 0U, (uint8_t)SL_LOG_ENV_WARNING };

    return Storage_post(NULL, 0U, &rec);
}

static void dht_note(Env *me, dev_status_t st)
{
    if (st == DEV_OK)
    {
        if (me->dht_fails >= TBD_ENV_FAILS_MAX)
        {
            (void)AoLog("ENVAO,state=ok,sensor=dht11\r\n");
        }
        me->dht_fails = 0U;
    }
    else if (me->dht_fails < TBD_ENV_FAILS_MAX)
    {
        me->dht_fails++;
        if (me->dht_fails == TBD_ENV_FAILS_MAX)
        {
            (void)AoLog("ENVAO,state=fault,sensor=dht11\r\n");
        }
    }
}

static void finish_cycle(Env *me, dev_status_t baro_status)
{
    char line[ENV_LINE_MAX];

    me->sample.baro_status = baro_status;
    SmartLock_EnvProcess(Platform_Millis(), &me->sample, line, sizeof(line), post_warning);
    (void)AoLog("%s", line);
    me->cycles++;
}

/* BMP180 не відповів у цьому циклі. true — вже TBD_ENV_FAILS_MAX поспіль */
static bool baro_failed(Env *me, dev_status_t st)
{
    finish_cycle(me, st);
    me->baro_fails++;
    if (me->baro_fails < TBD_ENV_FAILS_MAX)
    {
        return false;
    }
    me->baro_ok = false;
    me->faults++;
    (void)AoLog("ENVAO,state=fault,sensor=bmp180\r\n");
    return true;
}

/* ---- машина станів ------------------------------------------------------------------------ */

static QState Env_initial(Env *me, void const *par)
{
    Q_UNUSED_PAR(par);
    QActive_subscribe(&me->super, CAPTURE_WIN_OPEN_SIG);
    QActive_subscribe(&me->super, CAPTURE_WIN_CLOSE_SIG);
    QTimeEvt_armX(&me->tick, MS(TBD_PERIOD_ENV_US / 1000U), MS(TBD_PERIOD_ENV_US / 1000U));
    if (me->baro_ok)
    {
        return Q_TRAN(&Env_idle);
    }
    return Q_TRAN(&Env_fault);
}

/* Період настав. true — починати цикл; у вікні зйомки — після його кінця */
static bool tick_now(Env *me)
{
    if (me->window)
    {
        if (!me->tick_pending)
        {
            me->deferred++;
        }
        me->tick_pending = true;
        return false;
    }
    return true;
}

/* Вікно закрилось. true — відкладений цикл починати зараз */
static bool window_closed(Env *me)
{
    bool go = me->tick_pending;

    me->window = false;
    me->tick_pending = false;
    return go;
}

static QState Env_active(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case ENV_TICK_SIG:
            me->missed++;   /* сюди доходить лише посеред циклу: idle і fault обробляють самі */
            return Q_HANDLED();

        case CAPTURE_WIN_OPEN_SIG:
            me->window = true;
            return Q_HANDLED();

        case CAPTURE_WIN_CLOSE_SIG:
            me->window = false;
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Env_idle(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case ENV_TICK_SIG:
            if (tick_now(me))
            {
                return Q_TRAN(&Env_dht);
            }
            return Q_HANDLED();

        case CAPTURE_WIN_CLOSE_SIG:
            if (window_closed(me))
            {
                return Q_TRAN(&Env_dht);
            }
            return Q_HANDLED();

        default:
            return Q_SUPER(&Env_active);
    }
}

static QState Env_dht(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            memset(&me->sample, 0, sizeof(me->sample));
            me->dht_waiting = false;
            me->dht_t0_ms = Platform_Millis();
            me->port->dht_start();
            QTimeEvt_armX(&me->step, MS_MIN(ENV_DHT_START_MS), 0U);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->step);
            return Q_HANDLED();

        case ENV_STEP_SIG:
        {
            uint16_t us[40];
            dev_status_t st = me->port->dht_read(us);   /* ≈ 5 мс, див. ao_env.h */

            if ((st == DEV_ERR_STATE) &&
                ((uint32_t)(Platform_Millis() - me->dht_t0_ms) < ENV_DHT_WINDOW_MAX_MS))
            {
                /* Вікно відкрилось за ці 20 мс. Лінія лишається в LOW — для DHT11 це той самий старт */
                me->dht_waiting = true;
                QTimeEvt_armX(&me->step, MS(ENV_DHT_WINDOW_MAX_MS), 0U);
                return Q_HANDLED();
            }
            me->sample.dht_status = (st == DEV_OK) ? SmartLock_EnvDecodeDht(us, &me->sample.dht) : st;
            dht_note(me, me->sample.dht_status);
            if (me->baro_ok)
            {
                return Q_TRAN(&Env_bmp_temp);
            }
            finish_cycle(me, DEV_ERR_STATE);
            return Q_TRAN(&Env_fault);
        }

        case CAPTURE_WIN_CLOSE_SIG:
            me->window = false;
            if (me->dht_waiting)
            {
                me->dht_waiting = false;
                (void)QTimeEvt_rearm(&me->step, 1U);
            }
            return Q_HANDLED();

        default:
            return Q_SUPER(&Env_active);
    }
}

static QState Env_bmp_temp(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            scn_hold();   /* лише збірки 31 A/B */
            bus_convert(me, BMP180_CMD_TEMP);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->step);
            return Q_HANDLED();

        case ENV_STEP_SIG:
            me->reading = true;
            bus_read(me, BMP180_REG_OUT_MSB, 2U);
            return Q_HANDLED();

        case BUS_DONE_SIG:
        {
            BusDoneEvt const *d = Q_EVT_CAST(BusDoneEvt);

            if (!bus_reply(me, d))
            {
                return Q_HANDLED();
            }
            if (d->st != DEV_OK)
            {
                scn_release();
                if (baro_failed(me, d->st))
                {
                    return Q_TRAN(&Env_fault);
                }
                return Q_TRAN(&Env_idle);
            }
            if (!me->reading)
            {
                QTimeEvt_armX(&me->step, MS_MIN(BMP180_TEMP_WAIT_MS), 0U);
                return Q_HANDLED();
            }
            (void)bmp180_compensate_temp(&me->calib, ((int32_t)d->data[0] << 8) | d->data[1], &me->b5);
            return Q_TRAN(&Env_bmp_press);
        }

        default:
            return Q_SUPER(&Env_active);
    }
}

static QState Env_bmp_press(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            bus_convert(me, (uint8_t)(BMP180_CMD_PRESSURE | (me->oss << 6)));
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->step);
            scn_release();   /* лише збірки 31 A/B: кінець вимірювання BMP180 */
            return Q_HANDLED();

        case ENV_STEP_SIG:
            me->reading = true;
            bus_read(me, BMP180_REG_OUT_MSB, 3U);
            return Q_HANDLED();

        case BUS_DONE_SIG:
        {
            BusDoneEvt const *d = Q_EVT_CAST(BusDoneEvt);

            if (!bus_reply(me, d))
            {
                return Q_HANDLED();
            }
            if (d->st != DEV_OK)
            {
                if (baro_failed(me, d->st))
                {
                    return Q_TRAN(&Env_fault);
                }
                return Q_TRAN(&Env_idle);
            }
            if (!me->reading)
            {
                QTimeEvt_armX(&me->step, MS_MIN(bmp180_pressure_wait_ms(me->oss)), 0U);
                return Q_HANDLED();
            }
            me->sample.p_pa = bmp180_compensate_pressure(&me->calib, bmp180_raw_pressure(d->data, me->oss),
                                                         me->b5, me->oss);
            me->baro_fails = 0U;
            finish_cycle(me, DEV_OK);
            return Q_TRAN(&Env_idle);
        }

        default:
            return Q_SUPER(&Env_active);
    }
}

static QState Env_fault(Env *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->calibrating = false;
            me->waiting = false;   /* відповідь на перерваний пошук не наша */
            QTimeEvt_armX(&me->probe, MS(TBD_ENV_PROBE_MS), MS(TBD_ENV_PROBE_MS));
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->probe);
            return Q_HANDLED();

        case ENV_PROBE_SIG:
            if (!me->waiting)
            {
                me->calibrating = false;
                bus_read(me, BMP180_REG_ID, 1U);
            }
            return Q_HANDLED();

        case BUS_DONE_SIG:
        {
            BusDoneEvt const *d = Q_EVT_CAST(BusDoneEvt);

            if (!bus_reply(me, d) || (d->st != DEV_OK))
            {
                return Q_HANDLED();
            }
            if (!me->calibrating)
            {
                if (d->data[0] == BMP180_CHIP_ID)
                {
                    /* Датчик міг бути інший або щойно отримав живлення — коефіцієнти заново */
                    me->calibrating = true;
                    bus_read(me, BMP180_REG_CALIB, BMP180_CALIB_LEN);
                }
                return Q_HANDLED();
            }
            if (bmp180_parse_calib(d->data, &me->calib) == 0)
            {
                return Q_HANDLED();
            }
            me->baro_ok = true;
            me->baro_fails = 0U;
            (void)AoLog("ENVAO,state=ok,sensor=bmp180\r\n");
            return Q_TRAN(&Env_idle);
        }

        case ENV_TICK_SIG:
            if (tick_now(me))
            {
                return Q_TRAN(&Env_dht);   /* DHT11 працює і без BMP180 */
            }
            return Q_HANDLED();

        case CAPTURE_WIN_CLOSE_SIG:
            if (window_closed(me))
            {
                return Q_TRAN(&Env_dht);
            }
            return Q_HANDLED();

        default:
            return Q_SUPER(&Env_active);
    }
}
