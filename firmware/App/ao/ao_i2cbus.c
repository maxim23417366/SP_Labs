/**
  ******************************************************************************
  * @file    ao_i2cbus.c
  * @brief   ЛР5: AO I2cBus (див. ao_i2cbus.h). Діаграма — docs/statecharts/i2cbus.puml.
  ******************************************************************************
  */
#include "ao_i2cbus.h"

#include <string.h>

#include "ao_log.h"
#include "platform.h"

Q_DEFINE_THIS_MODULE("ao_i2cbus")

/* Сценарій 9.3.2: навмисне блокування в обробнику. 0 — робоча прошивка */
#ifndef QP_SCN_BUS_WAIT_MS
#define QP_SCN_BUS_WAIT_MS  0U
#endif

typedef struct
{
    QActive              super;
    QTimeEvt             recover;
    const i2cbus_port_t *port;
    uint8_t              fails;    /* збоїв шини поспіль */
    i2cbus_stats_t       stats;
} I2cBus;

static I2cBus l_bus;
QActive * const AO_I2cBus = &l_bus.super;

/* Сценарій 9.3.1 A/B (H06): 1 — запит не йде до AO I2cBus, обмін виконує задача клієнта під
 * м'ютексом шини (QpScn_I2cLock) і сама ставить собі BUS_DONE. 0 — звичайна прошивка */
#ifndef QP_SCN_I2C_MUTEX
#define QP_SCN_I2C_MUTEX  0
#endif

__attribute__((weak)) bool QpScn_I2cLock(void)
{
    return true;
}

__attribute__((weak)) void QpScn_I2cUnlock(void)
{
}

static dev_status_t exchange(I2cBus const *me, BusReqEvt const *r, BusDoneEvt *d);

/* Лише збірки 31 A/B: обмін у задачі клієнта під м'ютексом, відповідь — та сама BUS_DONE */
static void direct_req(BusReqEvt const *r)
{
    BusDoneEvt *d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);

    d->len = 0U;
    if (!QpScn_I2cLock())
    {
        d->st = DEV_ERR_TIMEOUT;
    }
    else
    {
        d->st = exchange(&l_bus, r, d);
        QpScn_I2cUnlock();
    }
    d->tag = r->tag;
    QACTIVE_POST(r->replyTo, &d->super, r->replyTo);
}

static QState I2cBus_initial(I2cBus *me, void const *par);
static QState I2cBus_serving(I2cBus *me, QEvt const *e);
static QState I2cBus_fault(I2cBus *me, QEvt const *e);

void I2cBus_ctor(const i2cbus_port_t *port)
{
    I2cBus * const me = &l_bus;

    memset(me, 0, sizeof(*me));
    QActive_ctor(&me->super, Q_STATE_CAST(&I2cBus_initial));
    QTimeEvt_ctorX(&me->recover, &me->super, BUS_RECOVER_SIG, 0U);
    me->port = port;
}

void I2cBus_stats(i2cbus_stats_t *out)
{
    *out = l_bus.stats;
}

/* ---- запити клієнтів ------------------------------------------------------------ */

static void post_req(QActive *from, uint16_t tag, bus_op_t op, uint8_t addr7, uint8_t reg,
                     const uint8_t *data, uint8_t len)
{
    BusReqEvt *r = Q_NEW(BusReqEvt, BUS_REQ_SIG);

    r->replyTo = from;
    r->tag = tag;
    r->op = (uint8_t)op;
    r->addr7 = addr7;
    r->reg = reg;
    r->len = len;
    if (data != NULL)
    {
        memcpy(r->data, data, len);
    }
    if (QP_SCN_I2C_MUTEX != 0)
    {
        direct_req(r);   /* лише збірки 31 A/B */
        QF_gc(&r->super);
        return;
    }
    QACTIVE_POST(AO_I2cBus, &r->super, from);
}

void I2cBus_postWrite(QActive *from, uint16_t tag, uint8_t addr7, const uint8_t *data, uint8_t len)
{
    Q_REQUIRE((len > 0U) && (len <= BUS_WR_MAX));
    post_req(from, tag, BUS_OP_WRITE, addr7, 0U, data, len);
}

void I2cBus_postRead(QActive *from, uint16_t tag, uint8_t addr7, uint8_t reg, uint8_t len)
{
    Q_REQUIRE((len > 0U) && (len <= BUS_RD_MAX));
    post_req(from, tag, BUS_OP_READ_REG, addr7, reg, NULL, len);
}

void I2cBus_postSccbRead(QActive *from, uint16_t tag, uint8_t addr7, uint8_t reg)
{
    post_req(from, tag, BUS_OP_SCCB_READ, addr7, reg, NULL, 1U);
}

void I2cBus_postProbe(QActive *from, uint16_t tag, uint8_t addr7)
{
    post_req(from, tag, BUS_OP_PROBE, addr7, 0U, NULL, 0U);
}

/* ---- обмін --------------------------------------------------------------------- */

static void reply(BusReqEvt const *r, BusDoneEvt *d)
{
    d->tag = r->tag;
    QACTIVE_POST(r->replyTo, &d->super, NULL);
}

static dev_status_t exchange(I2cBus const *me, BusReqEvt const *r, BusDoneEvt *d)
{
    dev_status_t st;

    d->len = 0U;
    switch (r->op)
    {
        case BUS_OP_WRITE:
            return me->port->write(r->addr7, r->data, r->len);
        case BUS_OP_READ_REG:
            st = me->port->read_reg(r->addr7, r->reg, d->data, r->len);
            break;
        case BUS_OP_SCCB_READ:
            st = me->port->sccb_read(r->addr7, r->reg, d->data);
            break;
        case BUS_OP_PROBE:
            return me->port->probe(r->addr7);
        default:
            return DEV_ERR_PARAM;
    }
    if (st == DEV_OK)
    {
        d->len = r->len;
    }
    return st;
}

/* ---- машина станів --------------------------------------------------------------- */

static QState I2cBus_initial(I2cBus *me, void const *par)
{
    Q_UNUSED_PAR(me);
    Q_UNUSED_PAR(par);
    return Q_TRAN(&I2cBus_serving);
}

static QState I2cBus_serving(I2cBus *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->fails = 0U;
            return Q_HANDLED();

        case BUS_REQ_SIG:
        {
            BusReqEvt const *r = Q_EVT_CAST(BusReqEvt);
            BusDoneEvt *d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);
            dev_status_t st = exchange(me, r, d);

#if (QP_SCN_BUS_WAIT_MS > 0U)
            Platform_DelayMs(QP_SCN_BUS_WAIT_MS);
#endif
            d->st = st;
            me->stats.requests++;
            reply(r, d);
            if ((st == DEV_ERR_BUS) || (st == DEV_ERR_TIMEOUT))
            {
                me->stats.errors++;
                me->fails++;
                if (me->fails >= TBD_BUS_FAILS_MAX)
                {
                    return Q_TRAN(&I2cBus_fault);
                }
            }
            else
            {
                /* Відповідь або NACK: лінії працюють */
                me->fails = 0U;
                if (st == DEV_ERR_NACK)
                {
                    me->stats.nacks++;
                }
            }
            return Q_HANDLED();
        }

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState I2cBus_fault(I2cBus *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->stats.faults++;
            (void)AoLog("I2CBUS,state=fault,errors=%lu\r\n", (unsigned long)me->stats.errors);
            /* Перша спроба — з найближчим тіком: запити, що вже в черзі, спершу отримають відповідь */
            QTimeEvt_armX(&me->recover, 1U, MS(TBD_BUS_RECOVER_MS));
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->recover);
            (void)AoLog("I2CBUS,state=serving,rejected=%lu\r\n", (unsigned long)me->stats.rejected);
            return Q_HANDLED();

        case BUS_REQ_SIG:
        {
            BusDoneEvt *d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);

            d->len = 0U;
            d->st = DEV_ERR_BUS;
            me->stats.requests++;
            me->stats.rejected++;
            reply(Q_EVT_CAST(BusReqEvt), d);
            return Q_HANDLED();
        }

        case BUS_RECOVER_SIG:
            if (me->port->recover() == DEV_OK)
            {
                return Q_TRAN(&I2cBus_serving);
            }
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}
