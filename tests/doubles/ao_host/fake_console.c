/**
  * @file    fake_console.c
  */
#include "fake_console.h"

#include <string.h>

#include "ao_host.h"

typedef struct
{
    QActive  super;
    QEQueue  held;
    QEvtPtr  held_sto[64];
} FakeConsole;

static FakeConsole l_fake;
QActive * const AO_Console = &l_fake.super;

char   fake_console_text[65536];
size_t fake_console_len;
bool   fake_console_hold;

static QEvt const release_evt = QEVT_INITIALIZER(TX_SPACE_SIG);

static QState run(FakeConsole *me, QEvt const *e)
{
    switch (e->sig)
    {
        case LOG_LINE_SIG:
            if (fake_console_hold)
            {
                (void)QActive_defer(&me->super, &me->held, e);
                return Q_HANDLED();
            }
            {
                LogLineEvt const *l = Q_EVT_CAST(LogLineEvt);

                if (fake_console_len + l->len < sizeof(fake_console_text))
                {
                    memcpy(&fake_console_text[fake_console_len], l->text, l->len);
                    fake_console_len += l->len;
                    fake_console_text[fake_console_len] = '\0';
                }
            }
            (void)QActive_recall(&me->super, &me->held);
            return Q_HANDLED();
        case TX_SPACE_SIG:
            (void)QActive_recall(&me->super, &me->held);
            return Q_HANDLED();
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState initial(FakeConsole *me, void const *par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&run);
}

void fake_console_start(uint8_t prio, uint16_t queue_len)
{
    memset(&l_fake, 0, sizeof(l_fake));
    QActive_ctor(&l_fake.super, Q_STATE_CAST(&initial));
    QEQueue_init(&l_fake.held, l_fake.held_sto, Q_DIM(l_fake.held_sto));
    fake_console_hold = false;
    fake_console_clear();
    ao_host_start(&l_fake.super, prio, queue_len);
}

void fake_console_clear(void)
{
    fake_console_len = 0U;
    fake_console_text[0] = '\0';
}

void fake_console_release(void)
{
    fake_console_hold = false;
    QACTIVE_POST(&l_fake.super, &release_evt, NULL);
}

bool fake_console_has(char const *text)
{
    return strstr(fake_console_text, text) != NULL;
}
