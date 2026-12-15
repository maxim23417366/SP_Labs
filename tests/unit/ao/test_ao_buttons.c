/**
  * @file    test_ao_buttons.c
  * @brief   ЛР5 (K04): AO Buttons на qp_host — прохід sl_buttons за подією з EXTI і за часовою
  *          подією дедлайну, без опитування в спокої. Логіку кнопок (антидребезг, код) перевіряє
  *          test_sl_buttons.c; тут — як AO її запускає. Lock не стартує: події лишаються в кільці
  *          event_queue.c і читаються SmartLock_TakeEvent().
  */
#include "unity.h"
#include "smartlock_hooks.h"
#include "ao_buttons.h"
#include "ao_host.h"
#include "app.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "fake_platform.h"
#include "platform.h"
#include "sl_buttons.h"

#include <string.h>

#define ALL_BTN  (PLATFORM_IN_BTN1 | PLATFORM_IN_BTN2 | PLATFORM_IN_BTN3 | PLATFORM_IN_BTN4 | PLATFORM_IN_LOCK)

static QEvt const s_edge = QEVT_INITIALIZER(BTN_EDGE_SIG);

/* bsp.c: поки подія-пробудження в черзі, нову EXTI не ставить; AO знімає позначку перед проходом */
static unsigned s_taken[2];

void SmartLock_IrqEdgeTaken(uint8_t which)
{
    TEST_ASSERT_TRUE(which < 2U);
    s_taken[which]++;
}

static void edge(void)   /* як Platform_IrqWake з EXTI */
{
    unsigned const before = s_taken[SL_IRQ_EDGE_BUTTONS];

    QACTIVE_POST(AO_Buttons, &s_edge, NULL);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(before + 1U, s_taken[SL_IRQ_EDGE_BUTTONS]);
}

static buttons_stats_t stats(void)
{
    buttons_stats_t s;

    Buttons_Stats(&s);
    return s;
}

static unsigned take(sl_event_type_t type)
{
    sl_event_t ev;
    unsigned   n = 0U;

    while (SmartLock_TakeEvent(&ev))
    {
        n += (ev.type == type) ? 1U : 0U;
    }
    return n;
}

void setUp(void)
{
    fake_platform_reset();
    fake_platform.now_ms = 1000U;
    memset(&app_devices, 0, sizeof(app_devices));
    fake_platform_set_inputs(ALL_BTN, 1);   /* усі відпущено (pull-up) */
    AppTasks_Init();   /* таблиця проходів sched: прохід AO іде через Sched_RunTask, як у ЛР4 */
    SmartLock_EventsInit();
    SmartLock_ButtonsInit();
    ao_host_reset(8U, 2U);
    Buttons_ctor();
    ao_host_start(AO_Buttons, AO_PRIO_BUTTONS, 8U);
    (void)ao_host_run();
    ao_host_ms(1U);   /* перший прохід — на першому тіку: вихідні рівні */
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
}

static void test_first_pass_on_first_tick_then_idle(void)
{
    uint32_t passes = stats().passes;

    TEST_ASSERT_EQUAL_UINT32(1U, passes);
    ao_host_ms(5000U);   /* у спокої AO не опитує кнопки */
    TEST_ASSERT_EQUAL_UINT32(passes, stats().passes);
}

static void test_b1_edge_then_debounce_deadline_gives_lock_request(void)
{
    fake_platform_set_inputs(PLATFORM_IN_LOCK, 0);   /* натиснуто */
    edge();
    TEST_ASSERT_EQUAL_UINT(0U, take(SL_EV_LOCK_REQUEST));   /* ще брязкіт */

    ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);                   /* дедлайн — BTN_TIMEOUT */
    TEST_ASSERT_TRUE(stats().timeouts >= 1U);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_LOCK_REQUEST));

    fake_platform_set_inputs(PLATFORM_IN_LOCK, 1);
    edge();
    ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
    TEST_ASSERT_EQUAL_UINT(0U, take(SL_EV_LOCK_REQUEST));   /* відпускання подій не дає */

    {
        uint32_t passes = stats().passes;

        ao_host_ms(TBD_CODE_TIMEOUT_MS + 100U);   /* дедлайнів немає — idle, без проходів */
        TEST_ASSERT_EQUAL_UINT32(passes, stats().passes);
    }
}

static void test_code_entry_and_timeout_deadline(void)
{
    static const uint32_t pin[4] = { PLATFORM_IN_BTN1, PLATFORM_IN_BTN2, PLATFORM_IN_BTN3, PLATFORM_IN_BTN4 };
    static const uint8_t  code[] = TBD_CODE_VALUE;

    for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
    {
        fake_platform_set_inputs(pin[code[i] - 1U], 0);
        edge();
        ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
        fake_platform_set_inputs(pin[code[i] - 1U], 1);
        edge();
        ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
    }
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_CODE_OK));

    /* Незавершене введення скидає часова подія тайм-ауту коду, а не опитування */
    fake_platform_set_inputs(PLATFORM_IN_BTN1, 0);
    edge();
    ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
    fake_platform_set_inputs(PLATFORM_IN_BTN1, 1);
    edge();
    ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
    TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
    ao_host_ms(TBD_CODE_TIMEOUT_MS + 2U);
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

static void test_edges_while_debouncing_do_not_break_deadline(void)
{
    fake_platform_set_inputs(PLATFORM_IN_LOCK, 0);
    for (unsigned i = 0U; i < 5U; i++)   /* брязкіт: кілька фронтів поспіль */
    {
        edge();
        ao_host_ms(2U);
    }
    ao_host_ms(TBD_BTN_DEBOUNCE_MS + 2U);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_LOCK_REQUEST));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_first_pass_on_first_tick_then_idle);
    RUN_TEST(test_b1_edge_then_debounce_deadline_gives_lock_request);
    RUN_TEST(test_code_entry_and_timeout_deadline);
    RUN_TEST(test_edges_while_debouncing_do_not_break_deadline);
    return UNITY_END();
}
