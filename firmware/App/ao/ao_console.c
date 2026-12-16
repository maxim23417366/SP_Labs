/**
  ******************************************************************************
  * @file    ao_console.c
  * @brief   ЛР5: AO Console (див. ao_console.h). Діаграма — docs/statecharts/console.puml.
  ******************************************************************************
  */
#include "ao_console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ao_log.h"
#include "ao_storage.h"
#include "app_config.h"
#include "cmd.h"
#include "evt.h"
#include "line_rx.h"
#include "perf.h"
#include "platform.h"

Q_DEFINE_THIS_MODULE("ao_console")

_Static_assert(AO_LINE_TEXT == CMD_LINE_MAX, "довжина команди — як у ЛР3–ЛР4");

/* Сценарій 9.3.4: 1 — LINE через QACTIVE_POST_FROM_ISR (переповнення → Q_onError).
 * 0 — робоча прошивка */
#ifndef QP_SCN_LINE_ASSERT
#define QP_SCN_LINE_ASSERT  0
#endif

typedef struct
{
    QActive               super;
    QTimeEvt              log_poll;
    const console_port_t *port;
    const console_cmd_t  *cmds;
    size_t                n_cmds;

    QEQueue               lines;         /* відкладені LINE */
    QEvtPtr               lines_sto[CONSOLE_DEFER_LINES];
    QEQueue               logs;          /* відкладені LOG_LINE */
    QEvtPtr               logs_sto[CONSOLE_DEFER_LEN];
    char                  held[AO_LOG_TEXT];   /* LOG_LINE, що чекає місця в кільці */
    size_t                held_len;
    bool                  log_recalled;  /* наступний LOG_LINE у черзі — з logs, а не новий */

    /* поточна команда */
    char                  cmd[AO_LINE_TEXT];
    char const           *args;
    console_step_t        step;          /* NULL — відповідь з одного рядка, він уже в line */
    uint32_t              step_no;
    char                  line[AO_LOG_TEXT];
    size_t                line_len;      /* > 0 — рядок чекає місця в кільці */
    bool                  print_posted;
    bool                  timed;         /* рядкова команда: мітки uart_cmd_rx / uart_cmd_tx */

    console_stats_t       stats;
} Console;

static Console l_console;
QActive * const AO_Console = &l_console.super;

/* Стан прийому належить ISR: Console його не торкається */
static line_rx_t         s_rx;
static line_kind_t       s_held_kind;
static volatile bool     s_held;         /* рядок у s_rx.text готовий, але не надісланий */
static volatile uint32_t s_lines_held;
static uint32_t          s_lines_lost;

static QEvt const print_evt = QEVT_INITIALIZER(PRINT_SIG);
static QEvt const tx_space_evt = QEVT_INITIALIZER(TX_SPACE_SIG);

static QState Console_initial(Console *me, void const *par);
static QState Console_ready(Console *me, QEvt const *e);
static QState Console_printing(Console *me, QEvt const *e);
static QState Console_delegated(Console *me, QEvt const *e);

void Console_ctor(const console_port_t *port, const console_cmd_t *cmds, size_t n_cmds)
{
    Console * const me = &l_console;

    Q_REQUIRE(port != NULL);
    memset(me, 0, sizeof(*me));
    memset(&s_rx, 0, sizeof(s_rx));
    s_held = false;
    s_lines_held = 0U;
    s_lines_lost = 0U;
    QActive_ctor(&me->super, Q_STATE_CAST(&Console_initial));
    QTimeEvt_ctorX(&me->log_poll, &me->super, LOG_POLL_SIG, 0U);
    QEQueue_init(&me->lines, me->lines_sto, Q_DIM(me->lines_sto));
    QEQueue_init(&me->logs, me->logs_sto, Q_DIM(me->logs_sto));
    BSP_traceDefer("Console", &me->lines);       /* I02: DEFER у QSTAT — рядки команд */
    BSP_traceDefer("Console_log", &me->logs);    /* рядки логу, поки друкується відповідь команди */
    me->port = port;
    me->cmds = cmds;
    me->n_cmds = n_cmds;
}

void Console_stats(console_stats_t *out)
{
    *out = l_console.stats;
    out->lines_lost = s_lines_lost;
    out->lines_held = s_lines_held;
}

/* ---- переривання ------------------------------------------------------------------- */

/* false — немає місця в пулі або черзі: рядок лишається в s_rx.text */
static bool line_post_from_isr(line_kind_t kind, char const *text, BaseType_t *woken)
{
    LineEvt *e;

#if (QP_SCN_LINE_ASSERT != 0)
    e = Q_NEW_FROM_ISR(LineEvt, LINE_SIG);
#else
    Q_NEW_X_FROM_ISR(e, LineEvt, CONSOLE_LINE_POOL_MARGIN, LINE_SIG);
    if (e == NULL)
    {
        return false;
    }
#endif
    e->kind = (uint8_t)kind;
    (void)strncpy(e->text, text, sizeof(e->text) - 1U);
    e->text[sizeof(e->text) - 1U] = '\0';
#if (QP_SCN_LINE_ASSERT != 0)
    QACTIVE_POST_FROM_ISR(AO_Console, &e->super, woken, NULL);
    return true;
#else
    return QACTIVE_POST_X_FROM_ISR(AO_Console, &e->super, CONSOLE_LINE_QUEUE_MARGIN, woken, NULL);
#endif
}

/* Байти беремо, лише коли попередній рядок надіслано: решта чекає в DMA-кільці */
void Console_rxFromISR(int (*get)(void), BaseType_t *woken)
{
    for (;;)
    {
        int c;

        if (s_held)
        {
            if (!line_post_from_isr(s_held_kind, s_rx.text, woken))
            {
                return;
            }
            s_held = false;
        }
        c = get();
        if (c == PLATFORM_UART_NONE)
        {
            return;
        }
        if (LineRx_feed(&s_rx, c, &s_held_kind))
        {
            s_held = true;
            if (!line_post_from_isr(s_held_kind, s_rx.text, woken))
            {
                s_lines_held++;
                return;
            }
            s_held = false;
        }
    }
}

void Console_txSpaceFromISR(BaseType_t *woken)
{
    /* Місця немає — не біда: продовжить часова подія LOG_POLL */
    (void)QACTIVE_POST_X_FROM_ISR(AO_Console, &tx_space_evt, CONSOLE_QUEUE_RESERVE, woken, NULL);
}

/* ---- вивід --------------------------------------------------------------------------- */

static bool write_text(Console *me, char const *text, size_t len)
{
    if (me->port->tx_free() < len)
    {
        return false;
    }
    me->port->tx_write(text, len);
    return true;
}

/* ---- рядки LOG_LINE ------------------------------------------------------------------ */

static void log_next(Console *me)
{
    if ((me->held_len == 0U) && !me->log_recalled)
    {
        me->log_recalled = QActive_recall(&me->super, &me->logs);
    }
}

static void log_line(Console *me, QEvt const *e)
{
    LogLineEvt const *l = Q_EVT_CAST(LogLineEvt);

    if (me->log_recalled)
    {
        me->log_recalled = false;   /* recall ставить подію на початок черги: це вона */
    }
    else if ((me->held_len > 0U) || (QEQueue_getUse(&me->logs) > 0U))
    {
        if (!QActive_defer(&me->super, &me->logs, e))
        {
            me->stats.logs_lost++;
        }
        return;
    }
    if (write_text(me, l->text, l->len))
    {
        me->stats.logs++;
        log_next(me);
    }
    else
    {
        me->stats.drains++;
        memcpy(me->held, l->text, l->len);
        me->held_len = l->len;
    }
}

/* У кільці TX з'явилось місце */
static void log_flush(Console *me)
{
    if (me->held_len > 0U)
    {
        if (!write_text(me, me->held, me->held_len))
        {
            return;
        }
        me->held_len = 0U;
        me->stats.logs++;
    }
    log_next(me);
}

static void defer_line(Console *me, QEvt const *e)
{
    if (!QActive_defer(&me->super, &me->lines, e))
    {
        s_lines_lost++;
    }
}

/* ---- команди -------------------------------------------------------------------------- */

static bool step_ping(char const *args, uint32_t step, char *out, size_t size)
{
    char t_us[21];

    if (step > 0U)
    {
        return false;
    }
    (void)Perf_FormatU64(t_us, sizeof(t_us), l_console.port->time_us());
    (void)snprintf(out, size, "PONG seq=%lu t_us=%s\r\n", strtoul(args, NULL, 10), t_us);
    return true;
}

static bool step_mark(char const *args, uint32_t step, char *out, size_t size)
{
    (void)step;
    (void)out;
    (void)size;
    Evt_LogArg("mark", (uint32_t)strtoul(args, NULL, 10));
    return false;
}

static bool step_help(char const *args, uint32_t step, char *out, size_t size)
{
    char const *text = Cmd_HelpLine(step);

    (void)args;
    if (text == NULL)
    {
        return false;
    }
    (void)snprintf(out, size, "%s\r\n", text);
    return true;
}

/* Подію оброблено — місце в черзі або пулі звільнилось: хай ISR надішле рядок, що чекав */
static void rx_resume(Console const *me)
{
    if (s_held && (me->port->rx_kick != NULL))
    {
        me->port->rx_kick();
    }
}

static void one_line(Console *me, char const *text)
{
    (void)snprintf(me->line, sizeof(me->line), "%s", text);
    me->line_len = strlen(me->line);
    me->step = NULL;
}

static bool journal_command(char const *cmd)
{
    static const struct
    {
        char const   *name;
        journal_cmd_t cmd;
    } map[] = { { "d", JOURNAL_DUMP }, { "e", JOURNAL_BENCH }, { "z", JOURNAL_CORRUPT },
                { "LOG ERASE", JOURNAL_ERASE } };

    for (size_t i = 0U; i < Q_DIM(map); i++)
    {
        if (strcmp(cmd, map[i].name) == 0)
        {
            LogCmdEvt *j = Q_NEW_X(LogCmdEvt, STORAGE_POOL_MARGIN, LOG_CMD_SIG);
            bool ok = false;

            if (j != NULL)
            {
                j->cmd = (uint8_t)map[i].cmd;
                ok = QACTIVE_POST_X(AO_Storage, &j->super, STORAGE_QUEUE_RESERVE, &l_console.super);
            }
            if (!ok)   /* пачка команд з ПК не має перезапускати замок */
            {
                (void)AoLog("FLOG,cmd=%s,err=busy\r\n", cmd);
            }
            return true;
        }
    }
    return false;
}

static console_step_t find_command(Console *me)
{
    static const console_cmd_t own[] = { { "PING ", step_ping }, { "MARK ", step_mark }, { "HELP", step_help } };

    for (size_t i = 0U; i < (Q_DIM(own) + me->n_cmds); i++)
    {
        const console_cmd_t *c = (i < Q_DIM(own)) ? &own[i] : &me->cmds[i - Q_DIM(own)];
        size_t n = strlen(c->name);
        bool with_args = (n > 1U) && (c->name[n - 1U] == ' ');

        if (with_args ? (strncmp(me->cmd, c->name, n) == 0) : (strcmp(me->cmd, c->name) == 0))
        {
            me->args = with_args ? &me->cmd[n] : "";
            return c->step;
        }
    }
    return NULL;
}

typedef enum
{
    CMD_FINISHED = 0,   /* відповідати нічого */
    CMD_PRINT,          /* стан printing */
    CMD_DELEGATED       /* стан delegated */
} cmd_next_t;

static cmd_next_t start_command(Console *me, LineEvt const *l)
{
    bool key = (l->kind == (uint8_t)LINE_KEY);

    me->line_len = 0U;
    me->step_no = 0U;
    me->step = NULL;
    me->timed = false;
    switch (l->kind)
    {
        case LINE_RX_LOST:
            Cmd_CountDropped();
            one_line(me, "ERR,cmd=dropped,reason=rx_lost\r\n");
            return CMD_PRINT;

        case LINE_TOO_LONG:
            Cmd_CountOverflow();
            (void)snprintf(me->line, sizeof(me->line), "# command too long (>%u)\r\n",
                           (unsigned)(AO_LINE_TEXT - 1U));
            me->line_len = strlen(me->line);
            return CMD_PRINT;

        default:
            break;
    }
    me->stats.lines++;
    memcpy(me->cmd, l->text, sizeof(me->cmd));
    me->step = find_command(me);
    if (me->step != NULL)
    {
        me->timed = !key;
        if (me->timed)
        {
            Evt_Log("uart_cmd_rx");
        }
        return CMD_PRINT;
    }
    if (journal_command(me->cmd))
    {
        if (!key)
        {
            Evt_Log("uart_cmd_rx");
            Evt_Log("uart_cmd_tx");
        }
        return CMD_FINISHED;   /* відповість Storage рядками LOG_LINE */
    }
    /* Мітки uart_cmd_rx / _tx і «unknown command» — там само, в cmd.c */
    if ((me->port->delegate != NULL) && me->port->delegate(me->cmd, key))
    {
        return CMD_DELEGATED;
    }
    if (key)
    {
        return CMD_FINISHED;   /* клавіша без обробника */
    }
    (void)snprintf(me->line, sizeof(me->line), "# unknown command '%s', HELP for list\r\n", me->cmd);
    me->line_len = strlen(me->line);
    return CMD_PRINT;
}

static void finish_command(Console *me)
{
    if (me->timed)
    {
        Evt_Log("uart_cmd_tx");
        me->timed = false;
    }
}

/* Колишня logger: порція фонових рядків. Рядок беремо, лише коли він точно влізе в кільце */
static void print_background(Console *me)
{
    char text[AO_LOG_TEXT];

    for (uint32_t n = 0U; (n < CONSOLE_LINES_PER_STEP) && (me->port->background != NULL) &&
                          (me->port->tx_free() >= sizeof(text)); n++)
    {
        size_t len;

        if (!me->port->background(text, sizeof(text) - 2U))
        {
            return;
        }
        len = strnlen(text, sizeof(text) - 3U);
        memcpy(&text[len], "\r\n", 2U);
        me->port->tx_write(text, len + 2U);
    }
}

/* LOG_POLL: ще й страховка прийому — суцільний потік без пауз не дає переривання IDLE */
static void log_poll(Console *me)
{
    if (me->port->rx_kick != NULL)
    {
        me->port->rx_kick();
    }
    log_flush(me);
    /* Фонові рядки — після відкладених: інакше вони забирали б щойно звільнене місце */
    if ((me->held_len == 0U) && (QEQueue_getUse(&me->logs) == 0U))
    {
        print_background(me);
    }
    /* Одноразова, заводиться знову після кожного кроку: періодична за голодування Console
     * (сценарій 23 A) накидала б у чергу по LOG_POLL кожні 10 мс */
    QTimeEvt_armX(&me->log_poll, MS(TBD_CONSOLE_LOG_POLL_MS), 0U);
}

static void post_print(Console *me)
{
    if (!me->print_posted)
    {
        me->print_posted = true;
        QACTIVE_POST(&me->super, &print_evt, &me->super);
    }
}

/* Вивести до CONSOLE_LINES_PER_STEP рядків. true — відповідь закінчено */
static bool print_some(Console *me)
{
    for (uint32_t n = 0U; n < CONSOLE_LINES_PER_STEP; n++)
    {
        if (me->line_len == 0U)
        {
            if ((me->step == NULL) || !me->step(me->args, me->step_no, me->line, sizeof(me->line)))
            {
                return true;
            }
            me->step_no++;
            me->line_len = strnlen(me->line, sizeof(me->line));
        }
        if (!write_text(me, me->line, me->line_len))
        {
            me->stats.drains++;
            return false;   /* далі — за TX_SPACE або LOG_POLL */
        }
        me->line_len = 0U;
    }
    post_print(me);
    return false;
}

/* ---- машина станів ------------------------------------------------------------------- */

static QState Console_initial(Console *me, void const *par)
{
    Q_UNUSED_PAR(par);
    QTimeEvt_armX(&me->log_poll, MS(TBD_CONSOLE_LOG_POLL_MS), 0U);
    return Q_TRAN(&Console_ready);
}

static QState Console_ready(Console *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            (void)QActive_recall(&me->super, &me->lines);
            return Q_HANDLED();

        case LOG_LINE_SIG:
            log_line(me, e);
            rx_resume(me);
            return Q_HANDLED();

        case LINE_SIG:
        {
            cmd_next_t next = start_command(me, Q_EVT_CAST(LineEvt));

            rx_resume(me);
            if (next == CMD_PRINT)
            {
                return Q_TRAN(&Console_printing);
            }
            if (next == CMD_DELEGATED)
            {
                return Q_TRAN(&Console_delegated);
            }
            (void)QActive_recall(&me->super, &me->lines);
            return Q_HANDLED();
        }

        case TX_SPACE_SIG:
            log_flush(me);
            return Q_HANDLED();

        case LOG_POLL_SIG:
            log_poll(me);
            return Q_HANDLED();

        case PRINT_SIG:
            me->print_posted = false;   /* запізнілий крок уже закінченої відповіді */
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Console_printing(Console *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            post_print(me);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            finish_command(me);
            return Q_HANDLED();

        case PRINT_SIG:
            me->print_posted = false;
            if (print_some(me))
            {
                return Q_TRAN(&Console_ready);
            }
            return Q_HANDLED();

        case TX_SPACE_SIG:
            log_flush(me);
            post_print(me);
            return Q_HANDLED();

        case LOG_POLL_SIG:
            log_poll(me);
            post_print(me);
            return Q_HANDLED();

        case LOG_LINE_SIG:
            log_line(me, e);
            rx_resume(me);
            return Q_HANDLED();

        case LINE_SIG:
            defer_line(me, e);
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Console_delegated(Console *me, QEvt const *e)
{
    switch (e->sig)
    {
        case CMD_DONE_SIG:
            return Q_TRAN(&Console_ready);

        case TX_SPACE_SIG:
            log_flush(me);
            return Q_HANDLED();

        case LOG_POLL_SIG:
            log_poll(me);
            return Q_HANDLED();

        case LOG_LINE_SIG:
            log_line(me, e);
            rx_resume(me);
            return Q_HANDLED();

        case LINE_SIG:
            defer_line(me, e);
            return Q_HANDLED();

        case PRINT_SIG:
            me->print_posted = false;
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}
