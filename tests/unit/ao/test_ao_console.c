/**
  * @file    test_ao_console.c
  * @brief   ЛР5: AO Console на справжньому QP/C: команди, рядки LOG, повне кільце TX.
  */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "ao_console.h"
#include "ao_log.h"
#include "app_config.h"
#include "cmd.h"
#include "evt.h"
#include "fake_platform.h"
#include "line_rx.h"
#include "platform.h"
#include "ao_host.h"

/* ---- UART: вхідний потік і кільце TX ------------------------------------------- */

static char     out[65536];      /* усе, що Console віддала в кільце */
static size_t   out_len;
static uint32_t ring_used;
static uint32_t ring_size;
static unsigned overruns;        /* tx_write більше, ніж вільно */
static char const *rx;

static uint32_t tx_free(void)
{
    return ring_size - ring_used;
}

static void tx_write(char const *text, size_t len)
{
    if (len > tx_free())
    {
        overruns++;
    }
    memcpy(&out[out_len], text, len);
    out_len += len;
    out[out_len] = '\0';
    ring_used += (uint32_t)len;
}

static uint64_t time_us(void)
{
    return 1000ULL * Platform_Millis();
}

/* Переривання TXE відправило n байтів; на порожньому кільці — TX_SPACE */
static void uart_sends(uint32_t n)
{
    BaseType_t woken = pdFALSE;

    if (ring_used == 0U)
    {
        return;
    }
    ring_used -= (n > ring_used) ? ring_used : n;
    if (ring_used == 0U)
    {
        Console_txSpaceFromISR(&woken);
    }
}

static int get(void)
{
    if ((rx == NULL) || (*rx == '\0'))
    {
        return PLATFORM_UART_NONE;
    }
    if (*rx == FAKE_UART_LOST)
    {
        rx++;
        return PLATFORM_UART_LOST;
    }
    return (unsigned char)*rx++;
}

static void type(char const *text)
{
    BaseType_t woken = pdFALSE;

    rx = text;
    Console_rxFromISR(get, &woken);
}

/* ---- Storage: лише запам'ятовує команди -------------------------------------------- */

typedef struct
{
    QActive super;
    uint8_t cmd[8];
    size_t  n;
} FakeStorage;

static FakeStorage l_storage;
QActive * const AO_Storage = &l_storage.super;

static QState storage_run(FakeStorage *me, QEvt const *e)
{
    if (e->sig == LOG_CMD_SIG)
    {
        me->cmd[me->n++ % 8U] = Q_EVT_CAST(LogCmdEvt)->cmd;
        return Q_HANDLED();
    }
    return Q_SUPER(&QHsm_top);
}

static QState storage_initial(FakeStorage *me, void const *par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&storage_run);
}

/* ---- команди застосунку --------------------------------------------------------------- */

#define STATS_LINES 40U

static bool step_stats(char const *args, uint32_t step, char *line, size_t size)
{
    (void)args;
    if (step >= STATS_LINES)
    {
        return false;
    }
    (void)snprintf(line, size, "STAT n=%lu aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n", (unsigned long)step);
    return true;
}

static bool step_mark(char const *args, uint32_t step, char *line, size_t size)
{
    if (step > 0U)
    {
        return false;
    }
    (void)snprintf(line, size, "MARKED %s\r\n", args);
    return true;
}

static const console_cmd_t cmds[] = { { "STATS", step_stats }, { "ECHO ", step_mark }, { "m", step_mark } };
/* Програмний запит переривання RX: у прошивці NVIC_SetPendingIRQ */
static void rx_kick(void)
{
    BaseType_t woken = pdFALSE;

    Console_rxFromISR(get, &woken);
}

/* Задача cmd ЛР4: запам'ятовує доручення, «виконує» його сам тест */
static char     job[AO_LINE_TEXT];
static bool     job_key;
static unsigned jobs;

static bool delegate(char const *cmd, bool key)
{
    (void)snprintf(job, sizeof(job), "%s", cmd);
    job_key = key;
    jobs++;
    return true;
}

static void job_done(void)
{
    static QEvt const done = QEVT_INITIALIZER(CMD_DONE_SIG);

    QACTIVE_POST(AO_Console, &done, NULL);
}

static const console_port_t port = { tx_free, tx_write, time_us, rx_kick, Evt_NextLine, NULL };
static const console_port_t port_lr4 = { tx_free, tx_write, time_us, rx_kick, Evt_NextLine, delegate };
static const console_port_t *use_port;

static void start(uint16_t small, uint16_t large, uint16_t queue)
{
    ao_host_reset(small, large);
    memset(&l_storage, 0, sizeof(l_storage));
    QActive_ctor(&l_storage.super, Q_STATE_CAST(&storage_initial));
    ao_host_start(&l_storage.super, 3U, 8U);
    Console_ctor(use_port, cmds, Q_DIM(cmds));
    ao_host_start(AO_Console, 2U, queue);
}

void setUp(void)
{
    fake_platform_reset();
    out_len = 0U;
    out[0] = '\0';
    ring_used = 0U;
    ring_size = 1024U;
    overruns = 0U;
    rx = NULL;
    jobs = 0U;
    use_port = &port;
    Evt_Init();
    Cmd_Reset();
    start(24U, 16U, 32U);
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, overruns, "запис у повне кільце");
}

static bool has(char const *s)
{
    return strstr(out, s) != NULL;
}

static unsigned count(char const *s)
{
    unsigned n = 0U;

    for (char const *p = out; (p = strstr(p, s)) != NULL; p++)
    {
        n++;
    }
    return n;
}

/* ---- розбір рядка ------------------------------------------------------------------------ */

static void test_line_rx_rules(void)
{
    line_rx_t r;
    line_kind_t k = LINE_KEY;

    memset(&r, 0, sizeof(r));
    TEST_ASSERT_FALSE(LineRx_feed(&r, '\n', &k));
    TEST_ASSERT_TRUE(LineRx_feed(&r, 'w', &k));
    TEST_ASSERT_EQUAL_INT(LINE_KEY, k);
    TEST_ASSERT_EQUAL_STRING("w", r.text);

    TEST_ASSERT_FALSE(LineRx_feed(&r, 'V', &k));
    TEST_ASSERT_FALSE(LineRx_feed(&r, 'E', &k));
    TEST_ASSERT_TRUE(LineRx_feed(&r, '\r', &k));
    TEST_ASSERT_EQUAL_INT(LINE_CMD, k);
    TEST_ASSERT_EQUAL_STRING("VE", r.text);

    for (unsigned i = 0U; i < AO_LINE_TEXT - 1U; i++)
    {
        TEST_ASSERT_FALSE(LineRx_feed(&r, 'A', &k));
    }
    TEST_ASSERT_TRUE(LineRx_feed(&r, '\n', &k));
    TEST_ASSERT_EQUAL_INT(LINE_CMD, k);              /* рівно CMD_LINE_MAX − 1 */
    for (unsigned i = 0U; i < AO_LINE_TEXT; i++)
    {
        (void)LineRx_feed(&r, 'A', &k);
    }
    TEST_ASSERT_TRUE(LineRx_feed(&r, '\n', &k));
    TEST_ASSERT_EQUAL_INT(LINE_TOO_LONG, k);

    /* «PING 12» без «2» не має стати «PING 1» */
    (void)LineRx_feed(&r, 'P', &k);
    TEST_ASSERT_FALSE(LineRx_feed(&r, PLATFORM_UART_LOST, &k));
    TEST_ASSERT_FALSE(LineRx_feed(&r, '1', &k));
    TEST_ASSERT_TRUE(LineRx_feed(&r, '\r', &k));
    TEST_ASSERT_EQUAL_INT(LINE_RX_LOST, k);
    TEST_ASSERT_TRUE(LineRx_feed(&r, 'w', &k));
}

/* ---- команди -------------------------------------------------------------------------------- */

static void test_ping_and_timestamps(void)
{
    fake_platform_advance_ms(5U);
    type("PING 42\r\n");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(has("PONG seq=42 t_us=5000\r\n"));
    ao_host_ms(TBD_CONSOLE_LOG_POLL_MS);     /* мітки EVT — фоном, як друкувала logger */
    TEST_ASSERT_TRUE(has("EVT t_us=5000 name=uart_cmd_rx\r\n"));
    TEST_ASSERT_TRUE(has("EVT t_us=5000 name=uart_cmd_tx\r\n"));
}

static void test_errors_have_lr4_texts(void)
{
    type("NOPE\r");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(has("# unknown command 'NOPE', HELP for list\r\n"));
    type("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\r");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(has("# command too long (>47)\r\n"));
    type("PI\xFENG 1\r");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(has("ERR,cmd=dropped,reason=rx_lost\r\n"));
    TEST_ASSERT_FALSE(has("PONG"));
    TEST_ASSERT_EQUAL_UINT32(1U, Cmd_LineOverflows());   /* лічильники STATS ті самі */
    TEST_ASSERT_EQUAL_UINT32(1U, Cmd_Dropped());
}

static void test_args_and_keys(void)
{
    type("ECHO 7\rm?");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(has("MARKED 7\r\n"));
    TEST_ASSERT_TRUE(has("MARKED \r\n"));
    TEST_ASSERT_FALSE(has("unknown"));   /* '?' без обробника — мовчки */
}

static void test_journal_commands_go_to_storage(void)
{
    type("dezLOG ERASE\r");
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_size_t(4U, l_storage.n);
    TEST_ASSERT_EQUAL_UINT8(JOURNAL_DUMP, l_storage.cmd[0]);
    TEST_ASSERT_EQUAL_UINT8(JOURNAL_BENCH, l_storage.cmd[1]);
    TEST_ASSERT_EQUAL_UINT8(JOURNAL_CORRUPT, l_storage.cmd[2]);
    TEST_ASSERT_EQUAL_UINT8(JOURNAL_ERASE, l_storage.cmd[3]);
}

/* Відповідь довша за кільце: Console не чекає, решта виходить за TX_SPACE */
static void test_long_answer_waits_for_ring_without_blocking(void)
{
    unsigned i;

    type("STATS\r");
    (void)ao_host_run();
    TEST_ASSERT_TRUE(count("STAT n=") < STATS_LINES);
    TEST_ASSERT_TRUE(AoLog("# other ao\r\n"));
    type("PING 1\r");
    for (i = 0U; (i < 50U) && !has("PONG"); i++)
    {
        uart_sends(1024U);
        (void)ao_host_run();
    }
    TEST_ASSERT_EQUAL_UINT(STATS_LINES, count("STAT n="));
    TEST_ASSERT_TRUE(has("STAT n=39 "));
    TEST_ASSERT_TRUE(has("# other ao\r\n"));
    TEST_ASSERT_TRUE(strstr(out, "PONG") > strstr(out, "STAT n=39 "));
}

/* TX_SPACE загубився — страхує часова подія */
static void test_poll_covers_lost_tx_space(void)
{
    type("STATS\r");
    (void)ao_host_run();
    for (unsigned i = 0U; i < 10U; i++)
    {
        ring_used = 0U;              /* кільце спорожніло, події немає */
        ao_host_ms(TBD_CONSOLE_LOG_POLL_MS);
    }
    TEST_ASSERT_EQUAL_UINT(STATS_LINES, count("STAT n="));
}

/* ---- рядки LOG ----------------------------------------------------------------------------------- */

static void test_logs_keep_order_through_draining(void)
{
    console_stats_t s;

    ring_size = 64U;                 /* влізає менше чотирьох рядків */
    for (unsigned i = 0U; i < 15U; i++)
    {
        TEST_ASSERT_TRUE(AoLog("line %02u 0123456789\r\n", i));
    }
    (void)ao_host_run();
    for (unsigned i = 0U; i < 15U; i++)
    {
        uart_sends(64U);
        (void)ao_host_run();
    }
    TEST_ASSERT_EQUAL_UINT(15U, count("line "));
    for (unsigned i = 0U; i < 15U; i++)
    {
        char want[32];

        (void)snprintf(want, sizeof(want), "line %02u 0123456789\r\n", i);
        TEST_ASSERT_EQUAL_STRING_LEN(want, &out[i * strlen(want)], strlen(want));
    }
    Console_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(15U, s.logs);
    TEST_ASSERT_EQUAL_UINT32(0U, s.logs_lost);
    TEST_ASSERT_TRUE(s.drains > 0U);
}

/* ---- сценарій 9.3.4 ------------------------------------------------------------------------------- */

/* 20 команд/с і швидше, поки UART встигає: жодна команда не губиться */
static void test_uart_flood_loses_no_command(void)
{
    console_stats_t s;
    char cmd[16];

    for (unsigned i = 0U; i < 500U; i++)
    {
        (void)snprintf(cmd, sizeof(cmd), "PING %u\r\n", i);
        type(cmd);
        (void)AoLog("# noise %u\r\n", i);
        ao_host_ms(10U);             /* 100 Гц; за 10 мс UART відправляє ≈ 115 байтів */
        uart_sends(115U);
    }
    for (unsigned i = 0U; i < 1000U; i++)
    {
        uart_sends(115U);
        ao_host_ms(10U);
    }
    Console_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(500U, s.lines);
    TEST_ASSERT_EQUAL_UINT32(0U, s.lines_lost);
    TEST_ASSERT_EQUAL_UINT(500U, count("PONG seq="));
}

/* 50 рядків без пауз в одному перериванні: зайві чекають у DMA-кільці, не губиться жоден */
static void test_burst_waits_in_dma_ring(void)
{
    console_stats_t s;
    static char burst[50U * 8U + 1U];

    start(CONSOLE_DEFER_LINES, 16U, 32U);   /* пул LINE не більший за чергу відкладених, як у bsp.c */
    burst[0] = '\0';
    for (unsigned i = 0U; i < 50U; i++)
    {
        strcat(burst, "PING 1\r");
    }
    type(burst);
    TEST_ASSERT_TRUE(*rx != '\0');    /* усе одразу не взято */
    for (unsigned i = 0U; i < 200U; i++)
    {
        (void)ao_host_run();
        uart_sends(1024U);
    }
    Console_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(50U, s.lines);
    TEST_ASSERT_EQUAL_UINT32(0U, s.lines_lost);
    TEST_ASSERT_TRUE(s.lines_held > 0U);
    TEST_ASSERT_EQUAL_UINT(50U, count("PONG seq=1 "));
    TEST_ASSERT_EQUAL_PTR(NULL, ao_host_error_module);
}

/* ---- команди, які до K06 виконує задача cmd ------------------------------------------ */

static void test_other_commands_are_delegated_one_at_a_time(void)
{
    use_port = &port_lr4;
    start(24U, 16U, 32U);
    type("CAM TEST\rPING 5\rw");
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(1U, jobs);
    TEST_ASSERT_EQUAL_STRING("CAM TEST", job);
    TEST_ASSERT_FALSE(job_key);
    TEST_ASSERT_FALSE(has("PONG"));          /* порядок відповідей — як у ЛР4 */

    TEST_ASSERT_TRUE(AoLog("CAM,result,status=ok\r\n"));
    job_done();
    (void)ao_host_run();
    TEST_ASSERT_TRUE(strstr(out, "PONG seq=5") > strstr(out, "CAM,result"));
    TEST_ASSERT_EQUAL_UINT(2U, jobs);
    TEST_ASSERT_EQUAL_STRING("w", job);
    TEST_ASSERT_TRUE(job_key);
    job_done();
    (void)ao_host_run();
}

/* Довга відповідь задачі cmd при повному кільці й командах, що вже чекають. Якби рядки
 * ставали в одну чергу за командами, пул скінчився б і cmd чекала б вічно. */
static void test_delegated_output_is_not_blocked_by_waiting_commands(void)
{
    unsigned sent = 0U;

    ring_size = 200U;
    use_port = &port_lr4;
    start(24U, 6U, 32U);
    type("STACKS\rPING 1\rPING 2\r");
    (void)ao_host_run();
    for (unsigned i = 0U; (i < 2000U) && (sent < 100U); i++)
    {
        char t[32];

        (void)snprintf(t, sizeof(t), "row %03u ................\r\n", sent);
        sent += AoLogText(t, strlen(t)) ? 1U : 0U;
        (void)ao_host_run();
        if ((i % 5U) == 4U)
        {
            uart_sends(60U);
            (void)ao_host_run();
        }
    }
    TEST_ASSERT_EQUAL_UINT(100U, sent);
    job_done();
    for (unsigned i = 0U; i < 50U; i++)
    {
        uart_sends(200U);
        ao_host_ms(TBD_CONSOLE_LOG_POLL_MS);
    }
    TEST_ASSERT_EQUAL_UINT(100U, count("row "));
    for (unsigned i = 1U; i < 100U; i++)
    {
        char a[12];
        char b[12];

        (void)snprintf(a, sizeof(a), "row %03u", i - 1U);
        (void)snprintf(b, sizeof(b), "row %03u", i);
        TEST_ASSERT_TRUE(strstr(out, a) < strstr(out, b));
    }
    TEST_ASSERT_TRUE(strstr(out, "PONG seq=1 ") > strstr(out, "row 099"));
    TEST_ASSERT_TRUE(has("PONG seq=2 "));
}

static void test_mark_and_help(void)
{
    type("MARK 42\rHELP\r");
    for (unsigned i = 0U; i < 10U; i++)
    {
        uart_sends(1024U);
        ao_host_ms(TBD_CONSOLE_LOG_POLL_MS);
    }
    TEST_ASSERT_TRUE(has("name=mark_42\r\n"));
    TEST_ASSERT_TRUE(has("# LR3: STATS [RAW|RESET] | MEM"));
    TEST_ASSERT_TRUE(has("then CAM EXPORT)\r\n"));
    TEST_ASSERT_EQUAL_UINT(2U, count("name=uart_cmd_rx\r\n"));
    TEST_ASSERT_EQUAL_UINT(2U, count("name=uart_cmd_tx\r\n"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_line_rx_rules);
    RUN_TEST(test_ping_and_timestamps);
    RUN_TEST(test_errors_have_lr4_texts);
    RUN_TEST(test_args_and_keys);
    RUN_TEST(test_journal_commands_go_to_storage);
    RUN_TEST(test_long_answer_waits_for_ring_without_blocking);
    RUN_TEST(test_poll_covers_lost_tx_space);
    RUN_TEST(test_logs_keep_order_through_draining);
    RUN_TEST(test_uart_flood_loses_no_command);
    RUN_TEST(test_burst_waits_in_dma_ring);
    RUN_TEST(test_other_commands_are_delegated_one_at_a_time);
    RUN_TEST(test_delegated_output_is_not_blocked_by_waiting_commands);
    RUN_TEST(test_mark_and_help);
    return UNITY_END();
}
