/**
  * @file    test_ao_i2cbus.c
  * @brief   ЛР5: AO I2cBus і рядки LOG на справжньому QP/C без плати.
  */
#include <string.h>

#include "unity.h"

#include "ao_client.h"
#include "ao_i2cbus.h"
#include "ao_log.h"
#include "evt.h"
#include "fake_console.h"
#include "fake_platform.h"
#include "ao_host.h"

static struct
{
    dev_status_t st;          /* результат наступних обмінів */
    dev_status_t recover_st;
    unsigned     xfers;
    unsigned     recovers;
    uint8_t      last_addr;
    uint8_t      last_reg;
    uint8_t      last_data[BUS_WR_MAX];
    size_t       last_len;
} port;

static dev_status_t p_write(uint8_t addr7, const uint8_t *data, size_t len)
{
    port.xfers++;
    port.last_addr = addr7;
    port.last_len = len;
    memcpy(port.last_data, data, len);
    fake_platform_advance_ms(1U);
    return port.st;
}

static dev_status_t p_read(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len)
{
    port.xfers++;
    port.last_addr = addr7;
    port.last_reg = reg;
    port.last_len = len;
    for (size_t i = 0U; i < len; i++)
    {
        data[i] = (uint8_t)(reg + i);
    }
    fake_platform_advance_ms(1U);
    return port.st;
}

static dev_status_t p_sccb(uint8_t addr7, uint8_t reg, uint8_t *val)
{
    port.xfers++;
    port.last_addr = addr7;
    port.last_reg = reg;
    *val = 0x76U;
    return port.st;
}

static dev_status_t p_probe(uint8_t addr7)
{
    port.xfers++;
    port.last_addr = addr7;
    return port.st;
}

static dev_status_t p_recover(void)
{
    port.recovers++;
    return port.recover_st;
}

static const i2cbus_port_t bus_port = { p_write, p_read, p_sccb, p_probe, p_recover };

static ao_client_t security;
static ao_client_t env;

void setUp(void)
{
    memset(&port, 0, sizeof(port));
    fake_platform_reset();
    ao_host_reset(16U, 8U);
    fake_console_start(1U, 16U);
    ao_client_start(&env, 2U, 8U);
    ao_client_start(&security, 3U, 8U);
    I2cBus_ctor(&bus_port);
    ao_host_start(AO_I2cBus, 9U, 4U);
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
}

static void test_read_replies_to_requester_with_tag(void)
{
    I2cBus_postRead(&security.super, 7U, 0x68U, 0x3BU, 14U);
    (void)ao_host_run();

    TEST_ASSERT_EQUAL_UINT(1U, security.n);
    TEST_ASSERT_EQUAL_UINT(0U, env.n);
    TEST_ASSERT_EQUAL_INT(BUS_DONE_SIG, security.got[0].e.sig);
    TEST_ASSERT_EQUAL_UINT16(7U, security.got[0].bus.tag);
    TEST_ASSERT_EQUAL_INT(DEV_OK, security.got[0].bus.st);
    TEST_ASSERT_EQUAL_UINT8(14U, security.got[0].bus.len);
    TEST_ASSERT_EQUAL_HEX8(0x3BU, security.got[0].bus.data[0]);
    TEST_ASSERT_EQUAL_HEX8(0x48U, security.got[0].bus.data[13]);
    TEST_ASSERT_EQUAL_HEX8(0x68U, port.last_addr);
}

static void test_write_and_sccb_read(void)
{
    const uint8_t w[2] = { 0xF4U, 0x2EU };

    I2cBus_postWrite(&env.super, 1U, 0x77U, w, 2U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, port.last_data, 2U);
    TEST_ASSERT_EQUAL_UINT8(0U, env.got[0].bus.len);

    I2cBus_postSccbRead(&env.super, 2U, 0x21U, 0x0AU);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_HEX8(0x76U, env.got[1].bus.data[0]);
    TEST_ASSERT_EQUAL_UINT8(1U, env.got[1].bus.len);
    TEST_ASSERT_EQUAL_HEX8(0x0AU, port.last_reg);
}

static void test_probe_reports_presence_without_data(void)
{
    I2cBus_postProbe(&env.super, 1U, 0x77U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_INT(DEV_OK, env.got[0].bus.st);
    TEST_ASSERT_EQUAL_UINT8(0U, env.got[0].bus.len);
    TEST_ASSERT_EQUAL_HEX8(0x77U, port.last_addr);

    port.st = DEV_ERR_NACK;
    I2cBus_postProbe(&env.super, 2U, 0x50U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_INT(DEV_ERR_NACK, env.got[1].bus.st);
}

static void test_requests_are_served_in_order(void)
{
    I2cBus_postRead(&env.super, 1U, 0x77U, 0xF6U, 2U);
    I2cBus_postRead(&security.super, 2U, 0x68U, 0x3BU, 14U);
    I2cBus_postRead(&env.super, 3U, 0x77U, 0xD0U, 1U);
    (void)ao_host_run();

    TEST_ASSERT_EQUAL_UINT(2U, env.n);
    TEST_ASSERT_EQUAL_UINT(1U, security.n);
    TEST_ASSERT_EQUAL_UINT16(1U, env.got[0].bus.tag);
    TEST_ASSERT_EQUAL_UINT16(3U, env.got[1].bus.tag);
}

static void test_nack_is_not_a_bus_fault(void)
{
    i2cbus_stats_t s;

    port.st = DEV_ERR_NACK;
    for (unsigned i = 0U; i < 5U; i++)
    {
        I2cBus_postRead(&env.super, 0U, 0x77U, 0xD0U, 1U);
        (void)ao_host_run();
        TEST_ASSERT_EQUAL_INT(DEV_ERR_NACK, env.got[i].bus.st);
        TEST_ASSERT_EQUAL_UINT8(0U, env.got[i].bus.len);
    }
    I2cBus_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(5U, s.nacks);
    TEST_ASSERT_EQUAL_UINT32(0U, s.faults);
    TEST_ASSERT_EQUAL_UINT(5U, port.xfers);
}

static void test_success_between_errors_resets_counter(void)
{
    i2cbus_stats_t s;

    for (unsigned i = 0U; i < 6U; i++)
    {
        port.st = ((i % 3U) == 2U) ? DEV_OK : DEV_ERR_TIMEOUT;
        I2cBus_postRead(&env.super, 0U, 0x77U, 0xD0U, 1U);
        (void)ao_host_run();
    }
    I2cBus_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(4U, s.errors);
    TEST_ASSERT_EQUAL_UINT32(0U, s.faults);
}

static void bus_to_fault(void)
{
    port.st = DEV_ERR_BUS;
    port.recover_st = DEV_ERR_BUS;
    for (unsigned i = 0U; i < TBD_BUS_FAILS_MAX; i++)
    {
        I2cBus_postRead(&env.super, 0U, 0x77U, 0xD0U, 1U);
        (void)ao_host_run();
    }
}

/* Сценарій 9.3.8: збій шини, відповідь одразу, відновлення */
static void test_fault_answers_at_once_and_recovers(void)
{
    i2cbus_stats_t s;

    bus_to_fault();
    I2cBus_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.faults);
    TEST_ASSERT_TRUE(fake_console_has("I2CBUS,state=fault,errors=3\r\n"));

    /* у fault шину не чіпаємо, але обидва клієнти отримують відповідь без тіку часу */
    I2cBus_postRead(&security.super, 5U, 0x68U, 0x3BU, 14U);
    I2cBus_postRead(&env.super, 6U, 0x77U, 0xD0U, 1U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(TBD_BUS_FAILS_MAX, port.xfers);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, security.got[0].bus.st);
    TEST_ASSERT_EQUAL_UINT16(5U, security.got[0].bus.tag);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, env.got[TBD_BUS_FAILS_MAX].bus.st);

    /* лінія досі в нулі: спроби тривають */
    ao_host_ms(1U + 2U * TBD_BUS_RECOVER_MS);
    TEST_ASSERT_EQUAL_UINT(3U, port.recovers);

    /* лінію відпустили: після найближчої спроби обмін продовжується */
    port.st = DEV_OK;
    port.recover_st = DEV_OK;
    ao_host_ms(TBD_BUS_RECOVER_MS);
    TEST_ASSERT_TRUE(fake_console_has("I2CBUS,state=serving,rejected=2\r\n"));
    I2cBus_postRead(&security.super, 8U, 0x68U, 0x3BU, 14U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_INT(DEV_OK, security.got[1].bus.st);

    /* часова подія зупинена: зайвих відновлень немає */
    ao_host_ms(5U * TBD_BUS_RECOVER_MS);
    TEST_ASSERT_EQUAL_UINT(4U, port.recovers);
}

static void test_fault_can_repeat(void)
{
    i2cbus_stats_t s;

    bus_to_fault();
    port.recover_st = DEV_OK;
    ao_host_ms(1U);
    bus_to_fault();
    I2cBus_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(2U, s.faults);
}

/* Сценарій 9.3.5: запитів більше, ніж блоків пулу — Q_NEW зупиняє систему */
static void test_pool_exhaustion_is_reported(void)
{
    ao_host_reset(1U, 4U);
    fake_console_start(1U, 16U);
    ao_client_start(&env, 2U, 8U);
    I2cBus_ctor(&bus_port);
    ao_host_start(AO_I2cBus, 9U, 4U);

    if (AO_HOST_EXPECT_ERROR())
    {
        I2cBus_postRead(&env.super, 1U, 0x77U, 0xD0U, 1U);
        (void)ao_host_run();   /* запит зайняв єдиний блок, на відповідь блока немає */
        TEST_FAIL_MESSAGE("очікувався Q_onError");
    }
    TEST_ASSERT_EQUAL_STRING("qf_dyn", ao_host_error_module);
    ao_host_reset(1U, 1U);
}

static void test_log_is_rejected_not_blocked(void)
{
    uint32_t before = AoLog_Rejected();
    unsigned ok = 0U;

    fake_console_hold = true;
    for (unsigned i = 0U; i < 20U; i++)
    {
        ok += AoLog("n=%u\r\n", i) ? 1U : 0U;
    }
    /* 8 блоків у пулі, AO_LOG_POOL_MARGIN завжди лишається */
    TEST_ASSERT_EQUAL_UINT(8U - AO_LOG_POOL_MARGIN, ok);
    TEST_ASSERT_EQUAL_UINT32(before + 20U - ok, AoLog_Rejected());
    (void)ao_host_run();
    fake_console_release();
    (void)ao_host_run();
    TEST_ASSERT_TRUE(fake_console_has("n=0\r\nn=1\r\n"));
    TEST_ASSERT_TRUE(AoLog("n=last\r\n"));
    (void)ao_host_run();
}

static void test_log_truncates_with_line_end_and_formats_evt(void)
{
    char big[300];

    memset(big, 'x', sizeof(big) - 1U);
    big[sizeof(big) - 1U] = '\0';
    TEST_ASSERT_TRUE(AoLog("%s\r\n", big));
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_size_t(AO_LOG_TEXT - 1U, fake_console_len);
    TEST_ASSERT_EQUAL_STRING("xx\r\n", &fake_console_text[fake_console_len - 4U]);

    fake_console_clear();
    TEST_ASSERT_TRUE(AoLogEvt(123456789ULL, "mark", 42U));
    TEST_ASSERT_TRUE(AoLogEvt(5ULL, "uart_cmd_rx", EVT_NOARG));
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_STRING("EVT t_us=123456789 name=mark_42\r\nEVT t_us=5 name=uart_cmd_rx\r\n",
                             fake_console_text);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_replies_to_requester_with_tag);
    RUN_TEST(test_write_and_sccb_read);
    RUN_TEST(test_probe_reports_presence_without_data);
    RUN_TEST(test_requests_are_served_in_order);
    RUN_TEST(test_nack_is_not_a_bus_fault);
    RUN_TEST(test_success_between_errors_resets_counter);
    RUN_TEST(test_fault_answers_at_once_and_recovers);
    RUN_TEST(test_fault_can_repeat);
    RUN_TEST(test_pool_exhaustion_is_reported);
    RUN_TEST(test_log_is_rejected_not_blocked);
    RUN_TEST(test_log_truncates_with_line_end_and_formats_evt);
    return UNITY_END();
}
