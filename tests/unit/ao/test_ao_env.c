/**
  * @file    test_ao_env.c
  * @brief   ЛР5: AO Env з AO I2cBus на моделях DHT11 і BMP180.
  */
#include <string.h>

#include "unity.h"

#include "ao_env.h"
#include "ao_i2cbus.h"
#include "ao_storage.h"
#include "app.h"
#include "app_config.h"
#include "event_queue.h"
#include "fake_console.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_sensors.h"
#include "ao_host.h"
#include "sl_env.h"

#define PERIOD_MS  (TBD_PERIOD_ENV_US / 1000U)

static bool     unplugged;       /* BMP180 від'єднано: NACK */
static bool     camera_window;   /* камера читає кадр */
static unsigned dht_starts;
static uint32_t dht_start_ms;
static uint32_t dht_low_ms;      /* скільки лінія була в LOW до обміну */

static dev_status_t b_write(uint8_t a, const uint8_t *d, size_t n)
{
    return unplugged ? DEV_ERR_NACK : fake_i2c_bus()->write(fake_i2c_bus()->ctx, a, d, n);
}

static dev_status_t b_read(uint8_t a, uint8_t r, uint8_t *d, size_t n)
{
    return unplugged ? DEV_ERR_NACK : fake_i2c_bus()->read_reg(fake_i2c_bus()->ctx, a, r, d, n);
}

static dev_status_t b_sccb(uint8_t a, uint8_t r, uint8_t *v)
{
    return b_read(a, r, v, 1U);
}

static dev_status_t b_recover(void)
{
    return DEV_OK;
}

static void dht_start(void)
{
    dht_starts++;
    dht_start_ms = Platform_Millis();
}

static dev_status_t dht_read(uint16_t us[40])
{
    if (camera_window)
    {
        return DEV_ERR_STATE;
    }
    dht_low_ms = Platform_Millis() - dht_start_ms;
    return Platform_Dht11Capture(us);
}

static dev_status_t b_probe(uint8_t addr7)
{
    (void)addr7;
    return DEV_ERR_NACK;
}

/* Storage тут не потрібна: досить того, що Env передала в журнал */
static sl_log_rec_t warning;
static unsigned     warnings;
static bool         storage_full;

bool Storage_post(QActive *replyTo, uint16_t tag, const sl_log_rec_t *rec)
{
    (void)tag;
    TEST_ASSERT_NULL(replyTo);
    if (storage_full)
    {
        return false;
    }
    warning = *rec;
    warnings++;
    return true;
}

/* Межі вікна зйомки: у прошивці — BSP_CaptureWindow() */
static void window(bool open)
{
    static QEvt const open_evt = QEVT_INITIALIZER(CAPTURE_WIN_OPEN_SIG);
    static QEvt const close_evt = QEVT_INITIALIZER(CAPTURE_WIN_CLOSE_SIG);

    camera_window = open;
    QACTIVE_PUBLISH(open ? &open_evt : &close_evt, NULL);
    (void)ao_host_run();
}

static const i2cbus_port_t bus_port = { b_write, b_read, b_sccb, b_probe, b_recover };
static const env_port_t env_port = { dht_start, dht_read };

static void start(const bmp180_t *baro)
{
    ao_host_reset(16U, 8U);
    fake_console_start(1U, 32U);
    Env_ctor(&env_port, baro);
    ao_host_start(AO_Env, 3U, 8U);
    I2cBus_ctor(&bus_port);
    ao_host_start(AO_I2cBus, 8U, 4U);
}

void setUp(void)
{
    fake_platform_reset();
    fake_i2c_reset();
    SmartLock_EnvInit();
    SmartLock_EventsInit();
    unplugged = false;
    camera_window = false;
    dht_starts = 0U;
    warnings = 0U;
    storage_full = false;
    TEST_ASSERT_EQUAL_INT(DEV_OK, fake_sensors_bmp_attach());
    fake_platform_dht_values(41U, 21U);
    start(&app_devices.baro);
    fake_platform.delay_total_ms = 0U;
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, fake_platform.delay_total_ms, "AO чекав у затримці");
}

static unsigned count(char const *s)
{
    unsigned n = 0U;

    for (char const *p = fake_console_text; (p = strstr(p, s)) != NULL; p++)
    {
        n++;
    }
    return n;
}

static void test_cycle_prints_the_lr4_line(void)
{
    ao_host_ms(PERIOD_MS + 60U);
    TEST_ASSERT_EQUAL_STRING("ENV,dht=ok,t_c=21.0,rh=41,bmp=ok,p_pa=69964\r\n", fake_console_text);
    TEST_ASSERT_EQUAL_UINT(1U, dht_starts);
    TEST_ASSERT_TRUE(dht_low_ms >= 18U);
}

static void test_period_is_two_seconds(void)
{
    env_stats_t s;

    ao_host_ms(5U * PERIOD_MS + 60U);
    Env_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(5U, s.cycles);
    TEST_ASSERT_EQUAL_UINT32(0U, s.missed);
    TEST_ASSERT_EQUAL_UINT(5U, count("ENV,dht=ok"));
}

/* FR-14: тривалий вихід за межу — рівно одна подія; коротший — жодної */
static void test_env_warning_after_duration(void)
{
    sl_event_t ev;

    fake_platform_dht_values(41U, (uint8_t)(TBD_ENV_T_MAX_C + 5));
    ao_host_ms(TBD_ENV_WARN_DURATION_MS);
    TEST_ASSERT_EQUAL_UINT(0U, warnings);
    storage_full = true;                     /* журнал зайнятий: спроба повториться */
    ao_host_ms(2U * PERIOD_MS);
    TEST_ASSERT_TRUE(SmartLock_EnvPostFailed() > 0U);
    storage_full = false;
    ao_host_ms(3U * PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, warnings);
    TEST_ASSERT_EQUAL_UINT8(SL_LOG_ENV_WARNING, warning.type);
    TEST_ASSERT_EQUAL_UINT32(SL_ENV_WARN_T, warning.arg);
    TEST_ASSERT_FALSE(SmartLock_TakeEvent(&ev));   /* замок про це не питають */
}

static void test_dht_failure_does_not_stop_pressure(void)
{
    fake_platform.dht_status = DEV_ERR_TIMEOUT;
    ao_host_ms(4U * PERIOD_MS + 60U);
    TEST_ASSERT_EQUAL_UINT(4U, count("ENV,dht=err,bmp=ok,p_pa=69964\r\n"));
    TEST_ASSERT_EQUAL_UINT(1U, count("ENVAO,state=fault,sensor=dht11\r\n"));
    TEST_ASSERT_FALSE(fake_console_has("sensor=bmp180"));
    fake_platform_dht_values(40U, 20U);
    ao_host_ms(PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, count("ENVAO,state=ok,sensor=dht11\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("ENV,dht=ok,t_c=20.0,rh=40,"));
}

/* Сценарій 9.3.7: від'єднали BMP180 → fault за три періоди → підключили → < 100 мс */
static void test_bmp180_fault_and_recovery_within_100_ms(void)
{
    env_stats_t s;

    unplugged = true;
    ao_host_ms(2U * PERIOD_MS + 60U);
    TEST_ASSERT_EQUAL_UINT(2U, count("bmp=err"));
    TEST_ASSERT_FALSE(fake_console_has("state=fault"));
    ao_host_ms(PERIOD_MS);
    TEST_ASSERT_TRUE(fake_console_has("ENVAO,state=fault,sensor=bmp180\r\n"));

    /* DHT11 вимірюється далі, повторного входу в fault не рахуємо */
    ao_host_ms(2U * PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(5U, count("ENV,dht=ok,t_c=21.0,rh=41,bmp=err\r\n"));
    Env_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.faults);

    unplugged = false;
    ao_host_ms(100U);
    TEST_ASSERT_TRUE(fake_console_has("ENVAO,state=ok,sensor=bmp180\r\n"));
    fake_console_clear();
    ao_host_ms(PERIOD_MS);
    TEST_ASSERT_TRUE(fake_console_has("bmp=ok,p_pa=69964\r\n"));
}

/* Найгірший момент підключення: за мить до чергового циклу DHT11 */
static void test_recovery_bound_at_any_phase(void)
{
    for (uint32_t phase = 0U; phase < PERIOD_MS; phase += 7U)
    {
        fake_console_clear();
        unplugged = true;
        start(NULL);
        ao_host_ms(PERIOD_MS + phase);
        TEST_ASSERT_FALSE(fake_console_has("state=ok"));
        unplugged = false;
        ao_host_ms(100U);
        TEST_ASSERT_TRUE_MESSAGE(fake_console_has("state=ok"), "відновлення довше за 100 мс");
    }
}

static void test_single_failure_is_not_a_fault(void)
{
    for (unsigned i = 0U; i < 4U; i++)
    {
        unplugged = (i % 2U) == 0U;
        ao_host_ms(PERIOD_MS + ((i == 0U) ? 60U : 0U));
    }
    TEST_ASSERT_EQUAL_UINT(2U, count("bmp=err"));
    TEST_ASSERT_EQUAL_UINT(2U, count("bmp=ok"));
    TEST_ASSERT_FALSE(fake_console_has("state=fault"));
}

static void test_wrong_chip_is_not_accepted(void)
{
    fake_i2c_device_regs(BMP180_I2C_ADDR)[BMP180_REG_ID] = 0x12U;
    start(NULL);
    ao_host_ms(500U);
    TEST_ASSERT_FALSE(fake_console_has("state=ok"));

    fake_i2c_device_regs(BMP180_I2C_ADDR)[BMP180_REG_ID] = BMP180_CHIP_ID;
    fake_i2c_device_regs(BMP180_I2C_ADDR)[BMP180_REG_CALIB] = 0xFFU;
    fake_i2c_device_regs(BMP180_I2C_ADDR)[BMP180_REG_CALIB + 1U] = 0xFFU;
    ao_host_ms(500U);
    TEST_ASSERT_FALSE(fake_console_has("state=ok"));
}

/* Період настав під час зйомки: цикл починається одразу після вікна */
static void test_cycle_waits_for_capture_window(void)
{
    env_stats_t s;

    ao_host_ms(PERIOD_MS - 100U);
    window(true);
    ao_host_ms(1200U);
    TEST_ASSERT_EQUAL_UINT(0U, dht_starts);
    window(false);
    ao_host_ms(60U);
    TEST_ASSERT_EQUAL_UINT(1U, count("ENV,dht=ok"));
    Env_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.deferred);

    window(true);                            /* вікно без періоду зайвого циклу не дає */
    window(false);
    ao_host_ms(60U);
    TEST_ASSERT_EQUAL_UINT(1U, dht_starts);
}

/* Вікно відкрилось, коли старт DHT11 уже зроблено: обмін — після вікна */
static void test_started_dht_waits_for_window_end(void)
{
    ao_host_ms(PERIOD_MS + 5U);
    TEST_ASSERT_EQUAL_UINT(1U, dht_starts);
    window(true);
    ao_host_ms(1000U);
    TEST_ASSERT_EQUAL_size_t(0U, fake_console_len);
    window(false);
    ao_host_ms(40U);
    TEST_ASSERT_EQUAL_UINT(1U, count("ENV,dht=ok"));
    TEST_ASSERT_EQUAL_UINT(1U, dht_starts);

    fake_console_clear();                    /* кінець вікна загубився: dht=err, цикл не зависає */
    ao_host_ms(PERIOD_MS - 1045U + 5U);
    window(true);
    ao_host_ms(2U * ENV_DHT_WINDOW_MAX_MS);
    TEST_ASSERT_EQUAL_UINT(1U, count("ENV,dht=err,bmp=ok"));
    window(false);
}

/* BMP180 немає, і йде зйомка: пошук триває, DHT11 чекає */
static void test_window_in_fault(void)
{
    start(NULL);
    unplugged = true;
    ao_host_ms(PERIOD_MS - 100U);
    window(true);
    ao_host_ms(500U);
    TEST_ASSERT_EQUAL_UINT(0U, dht_starts);
    window(false);
    ao_host_ms(60U);
    TEST_ASSERT_EQUAL_UINT(1U, count("ENV,dht=ok,t_c=21.0,rh=41,bmp=err"));
}

static void test_bus_wait_is_measured(void)
{
    env_stats_t s;

    fake_platform.cycles_step = 10U;
    ao_host_ms(PERIOD_MS + 60U);
    Env_stats(&s);
    TEST_ASSERT_TRUE(s.bus_wait_max_us > 0U);
    TEST_ASSERT_TRUE(s.bus_wait_avg_us <= s.bus_wait_max_us);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cycle_prints_the_lr4_line);
    RUN_TEST(test_period_is_two_seconds);
    RUN_TEST(test_env_warning_after_duration);
    RUN_TEST(test_dht_failure_does_not_stop_pressure);
    RUN_TEST(test_bmp180_fault_and_recovery_within_100_ms);
    RUN_TEST(test_recovery_bound_at_any_phase);
    RUN_TEST(test_single_failure_is_not_a_fault);
    RUN_TEST(test_wrong_chip_is_not_accepted);
    RUN_TEST(test_cycle_waits_for_capture_window);
    RUN_TEST(test_started_dht_waits_for_window_end);
    RUN_TEST(test_window_in_fault);
    RUN_TEST(test_bus_wait_is_measured);
    return UNITY_END();
}
