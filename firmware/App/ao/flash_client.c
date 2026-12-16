/**
  ******************************************************************************
  * @file    flash_client.c
  * @brief   ЛР5: запит клієнта до AO Flash (див. flash_client.h).
  ******************************************************************************
  */
#include "flash_client.h"

#include <string.h>

void FlashClient_init(flash_client_t *c, QActive *ao)
{
    memset(c, 0, sizeof(*c));
    c->ao = ao;
}

static void send(flash_client_t *c)
{
    FlashReqEvt *r = Q_NEW(FlashReqEvt, FLASH_REQ_SIG);

    c->tag++;
    r->replyTo = c->ao;
    r->buf = c->buf;
    r->addr = c->addr;
    r->len = c->len;
    r->tag = c->tag;
    r->op = c->op;
    AoMeter_start(&c->wait);
    QACTIVE_POST(AO_Flash, &r->super, c->ao);
}

/* У вікні зйомки запит лише запам'ятовується: надішле FlashClient_hold(c, false) */
static void send_or_hold(flash_client_t *c)
{
    if (c->hold)
    {
        c->pending = true;
        c->held++;
        return;
    }
    send(c);
}

void FlashClient_request(flash_client_t *c, flash_op_t op, uint32_t addr, uint8_t *buf, uint16_t len)
{
    c->op = (uint8_t)op;
    c->addr = addr;
    c->buf = buf;
    c->len = len;
    c->t0_ms = Platform_Millis();
    send_or_hold(c);
}

void FlashClient_retry(flash_client_t *c)
{
    send_or_hold(c);
}

void FlashClient_hold(flash_client_t *c, bool on)
{
    c->hold = on;
    if (!on && c->pending)
    {
        c->pending = false;
        send(c);
    }
}

flash_res_t FlashClient_done(flash_client_t *c, FlashDoneEvt const *e, dev_status_t *st)
{
    if (e->tag != c->tag)
    {
        return FLASH_RES_STALE;
    }
    AoMeter_stop(&c->wait);
    /* I03: лише SL_WAIT_EVT=1; власне ім'я — запити Storage перекриваються з запитами задач ЛР4 */
    AoMeter_logPair(&c->wait, "flash_req_storage", "flash_done_storage");
    *st = e->st;
    if (e->busy)
    {
        if ((uint32_t)(Platform_Millis() - c->t0_ms) < FLASH_BUSY_LIMIT_MS)
        {
            return FLASH_RES_BUSY;
        }
        *st = DEV_ERR_TIMEOUT;
    }
    return FLASH_RES_DONE;
}
