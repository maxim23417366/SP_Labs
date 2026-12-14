/**
  ******************************************************************************
  * @file    test_qp_probe.c
  * @brief   ЛР5 (K02): тестовий AO QpProbe на хостовому порті QP/C (tests/qp_host) —
  *          періодична часова подія, entry / exit, лічильник. Заразом зразок для тестів
  *          AO K03–K05: старт AO, тіки, перевірка стану через наслідки.
  ******************************************************************************
  */
#include "unity.h"
#include "qp_host.h"
#include "ao.h"
#include "qp_probe.h"
#include "fake_platform.h"
#include "perf.h"

static QEvtPtr     s_qsto[4];
static QSubscrList s_subscr[MAX_PUB_SIG];

void setUp(void)
{
    fake_platform_reset();
    Perf_Init();
    QpHost_Reset();
    QActive_psInit(s_subscr, Q_DIM(s_subscr));
    QpProbe_ctor();
    QActive_start(AO_QpProbe, (QPrioSpec)AO_PRIO_PROBE, s_qsto, Q_DIM(s_qsto), (void *)0, 0U, (void *)0);
}

void tearDown(void)
{
}

static void test_no_tick_before_period(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, QpHost_Tick(MS(1000) - 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, QpProbe_Stats().ticks);
}

static void test_tick_exactly_at_period_then_periodic(void)
{
    (void)QpHost_Tick(MS(1000));
    TEST_ASSERT_EQUAL_UINT32(1U, QpProbe_Stats().ticks);

    /* періодична: ще рівно 3 періоди — ще 3 події, без накопичення похибки (§5.6) */
    TEST_ASSERT_EQUAL_UINT32(3U, QpHost_Tick(3U * MS(1000)));
    TEST_ASSERT_EQUAL_UINT32(4U, QpProbe_Stats().ticks);
}

/* n тіків, годинник фейкової платформи йде разом з тіком (1 тік = 1 мс) */
static void tick_ms(uint32_t n)
{
    while (n-- > 0U)
    {
        fake_platform.now_ms++;
        (void)QpHost_Tick(1U);
    }
}

static void test_stats_reset_by_ctor_and_period_measured_by_dwt(void)
{
    qp_probe_stats_t st = QpProbe_Stats();

    TEST_ASSERT_EQUAL_UINT32(0U, st.ticks);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, st.period_min_us);   /* інтервалу ще не було */
    TEST_ASSERT_EQUAL_UINT32(0U, st.period_max_us);

    tick_ms(3U * MS(1000));
    st = QpProbe_Stats();
    TEST_ASSERT_EQUAL_UINT32(3U, st.ticks);
    TEST_ASSERT_UINT32_WITHIN(1000U, 1000000U, st.period_min_us);   /* 1 с за DWT, ± 1 мс */
    TEST_ASSERT_UINT32_WITHIN(1000U, 1000000U, st.period_max_us);
}

static void test_ms_rounds_up_to_ticks(void)
{
    TEST_ASSERT_EQUAL_UINT32(1000U, MS(1000));
    TEST_ASSERT_EQUAL_UINT32(1U, MS(1));
    TEST_ASSERT_EQUAL_UINT32(0U, MS(0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_tick_before_period);
    RUN_TEST(test_tick_exactly_at_period_then_periodic);
    RUN_TEST(test_stats_reset_by_ctor_and_period_measured_by_dwt);
    RUN_TEST(test_ms_rounds_up_to_ticks);
    return UNITY_END();
}
