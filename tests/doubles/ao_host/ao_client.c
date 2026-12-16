/**
  * @file    ao_client.c
  */
#include "ao_client.h"

#include <string.h>

#include "ao_host.h"

static QState run(ao_client_t *me, QEvt const *e)
{
    size_t size;

    switch (e->sig)
    {
        case BUS_DONE_SIG:   size = sizeof(BusDoneEvt); break;
        case FLASH_DONE_SIG: size = sizeof(FlashDoneEvt); break;
        case LOG_ID_SIG: size = sizeof(LogIdEvt); break;
        case CAPTURE_DONE_SIG: size = sizeof(CaptureDoneEvt); break;
        default:             return Q_SUPER(&QHsm_top);
    }
    if (me->n < AO_CLIENT_LOG)
    {
        memcpy(&me->got[me->n], e, size);
    }
    me->n++;
    return Q_HANDLED();
}

static QState initial(ao_client_t *me, void const *par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&run);
}

void ao_client_start(ao_client_t *c, uint8_t prio, uint16_t queue_len)
{
    memset(c, 0, sizeof(*c));
    QActive_ctor(&c->super, Q_STATE_CAST(&initial));
    ao_host_start(&c->super, prio, queue_len);
}
