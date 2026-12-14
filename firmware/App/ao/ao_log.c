/**
  ******************************************************************************
  * @file    ao_log.c
  * @brief   ЛР5: рядок логу — подія LOG до Console (див. ao_log.h).
  ******************************************************************************
  */
#include "ao_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ao_events.h"
#include "evt.h"

/* Вимірювальний лічильник (виняток з правила про спільні змінні, методичка §4.1 п. 4) */
static volatile uint32_t s_rejected;

static LogLineEvt *log_new(void)
{
    LogLineEvt *e = Q_NEW_X(LogLineEvt, AO_LOG_POOL_MARGIN, LOG_LINE_SIG);

    if (e == NULL)
    {
        s_rejected++;
    }
    return e;
}

static bool log_post(LogLineEvt *e, int n)
{
    if (n < 0)
    {
        n = 0;
    }
    if (n >= (int)sizeof(e->text))
    {
        /* Обрізаний рядок усе одно закінчується "\r\n", щоб не злився з наступним */
        n = (int)sizeof(e->text) - 1;
        e->text[n - 2] = '\r';
        e->text[n - 1] = '\n';
    }
    e->len = (uint16_t)n;
    if (!QACTIVE_POST_X(AO_Console, &e->super, AO_LOG_QUEUE_MARGIN, NULL))
    {
        s_rejected++;   /* подію в пул уже повернув QP */
        return false;
    }
    return true;
}

bool AoLog(char const *fmt, ...)
{
    LogLineEvt *e = log_new();
    va_list ap;
    int n;

    if (e == NULL)
    {
        return false;
    }
    va_start(ap, fmt);
    n = vsnprintf(e->text, sizeof(e->text), fmt, ap);
    va_end(ap);
    return log_post(e, n);
}

bool AoLogText(char const *text, size_t len)
{
    LogLineEvt *e = log_new();

    if (e == NULL)
    {
        return false;
    }
    len = (len < sizeof(e->text)) ? len : (sizeof(e->text) - 1U);
    memcpy(e->text, text, len);
    e->text[len] = '\0';
    return log_post(e, (int)len);
}

bool AoLogEvt(uint64_t t_us, char const *name, uint32_t arg)
{
    LogLineEvt *e = log_new();
    int n;

    if (e == NULL)
    {
        return false;
    }
    n = Evt_Format(e->text, sizeof(e->text) - 2U, t_us, name, arg);
    if ((n >= 0) && (n < (int)sizeof(e->text) - 2))
    {
        e->text[n++] = '\r';
        e->text[n++] = '\n';
        e->text[n] = '\0';
    }
    else
    {
        n = (int)sizeof(e->text);
    }
    return log_post(e, n);
}

uint32_t AoLog_Rejected(void)
{
    return s_rejected;
}
