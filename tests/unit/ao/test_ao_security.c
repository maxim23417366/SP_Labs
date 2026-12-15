/**
  * @file    test_ao_security.c
  * @brief   ЛР5 (K04): AO Security на qp_host разом зі справжнім AO I2cBus (порт шини — дубль):
  *          період 20 мс, MPU-6050 подією BUS_REQ / BUS_DONE, TAMPER, геркон, PIR з EXTI, рух серво.
  *          Логіку порогів перевіряє test_sl_security.c; тут — як AO її виконує. Lock не стартує:
  *          події — у кільці event_queue.c.
  */
#include "unity.h"
#include "ao_host.h"
#include "ao_i2cbus.h"
#include "ao_security.h"
#include "app.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "fake_platform.h"
#include "mpu6050.h"
#include "platform.h"
#include "sl_security.h"

#include <string.h>

/* ---- порт шини: MPU-6050 за адресою 0x68 --------------------------------------- */

static struct
{
    dev_status_t st;
    unsigned     reads;
    int16_t      ax;   /* вісь X акселерометра в зразку */
} bus;

static dev_status_t p_write(uint8_t addr7, const uint8_t *data, size_t len)
{
    (void)addr7;
    (void)data;
    (void)len;
    return bus.st;
}

static dev_status_t p_read(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len)
{
    TEST_ASSERT_EQUAL_HEX8(MPU6050_I2C_ADDR, addr7);
    TEST_ASSERT_EQUAL_HEX8(MPU6050_REG_ACCEL_XOUT_H, reg);
    TEST_ASSERT_EQUAL_UINT(MPU6050_SAMPLE_LEN, len);
    bus.reads++;
    memset(data, 0, len);
    data[0] = (uint8_t)((uint16_t)bus.ax >> 8);
    data[1] = (uint8_t)bus.ax;
    data[4] = 0x40U;   /* Z = 1 g: зразок не нульовий */
    return bus.st;
}

static dev_status_t p_sccb(uint8_t addr7, uint8_t reg, uint8_t *val)
{
    (void)addr7;
    (void)reg;
    *val = 0U;
    return bus.st;
}

static dev_status_t p_probe(uint8_t addr7)
{
    (void)addr7;
    return bus.st;
}

static dev_status_t p_recover(void)
{
    return DEV_OK;
}

static const i2cbus_port_t s_port = { p_write, p_read, p_sccb, p_probe, p_recover };

/* ---- допоміжне ------------------------------------------------------------------ */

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

static security_stats_t stats(void)
{
    security_stats_t s;

    Security_Stats(&s);
    return s;
}

void setUp(void)
{
    fake_platform_reset();
    fake_platform.now_ms = 1000U;
    memset(&bus, 0, sizeof(bus));
    bus.st = DEV_OK;
    memset(&app_devices, 0, sizeof(app_devices));
    app_devices.mpu_status = DEV_OK;
    app_devices.mpu.addr7 = MPU6050_I2C_ADDR;
    fake_platform_set_inputs(PLATFORM_IN_DOOR | PLATFORM_IN_PIR, 0);   /* двері зачинені, PIR тихо */
    AppTasks_Init();   /* таблиця проходів sched: прохід AO іде через Sched_RunTask, як у ЛР4 */
    SmartLock_EventsInit();
    SmartLock_SecurityInit();
    ao_host_reset(16U, 4U);
    I2cBus_ctor(&s_port);
    ao_host_start(AO_I2cBus, AO_PRIO_I2CBUS, 8U);
    Security_ctor();
    ao_host_start(AO_Security, AO_PRIO_SECURITY, 8U);
    (void)ao_host_run();
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
}

static void test_reads_mpu_every_20_ms_through_i2cbus(void)
{
    ao_host_ms(TBD_SECURITY_PERIOD_MS - 1U);
    TEST_ASSERT_EQUAL_UINT(0U, bus.reads);
    ao_host_ms(1U);
    TEST_ASSERT_EQUAL_UINT(1U, bus.reads);
    ao_host_ms(4U * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(5U, bus.reads);
    TEST_ASSERT_EQUAL_UINT32(5U, stats().bus_requests);
    TEST_ASSERT_EQUAL_UINT32(5U, stats().bus_wait.count);   /* очікування BUS_REQ → BUS_DONE виміряно */
}

static void test_shock_after_baseline_gives_tamper(void)
{
    ao_host_ms((TBD_MPU_BASELINE_SAMPLES + 2U) * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(0U, take(SL_EV_TAMPER));
    bus.ax = 8000;   /* стрибок ≈ 490 мg > поріг */
    ao_host_ms(TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_TAMPER));
}

static void test_bus_error_counts_as_mpu_error(void)
{
    bus.st = DEV_ERR_TIMEOUT;
    ao_host_ms(TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT32(1U, SlSecurity_MpuErrors());
    TEST_ASSERT_EQUAL_UINT32(1U, stats().bus_errors);
}

static void test_mpu_not_ready_no_bus_request(void)
{
    app_devices.mpu_status = DEV_ERR_STATE;
    ao_host_ms(3U * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(0U, bus.reads);
}

static void test_door_debounced_on_ticks(void)
{
    ao_host_ms(TBD_DOOR_DEBOUNCE_MS + 2U * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_DOOR_CLOSED));   /* перший стабільний стан */
    fake_platform_set_inputs(PLATFORM_IN_DOOR, 1);         /* відчинили */
    ao_host_ms(TBD_DOOR_DEBOUNCE_MS + 2U * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_DOOR_OPEN));
}

static void test_servo_moved_publication_holds_door(void)
{
    static QEvt const moved = QEVT_INITIALIZER(SERVO_MOVED_SIG);

    ao_host_ms(TBD_DOOR_DEBOUNCE_MS + 2U * TBD_SECURITY_PERIOD_MS);
    (void)take(SL_EV_DOOR_CLOSED);
    QACTIVE_PUBLISH(&moved, NULL);   /* Lock рушив засувку */
    fake_platform_set_inputs(PLATFORM_IN_DOOR, 1);   /* поштовх засувки */
    ao_host_ms(TBD_DOOR_SERVO_HOLD_MS - TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(0U, take(SL_EV_DOOR_OPEN));
    TEST_ASSERT_TRUE(SlSecurity_DoorServoHolds() > 0U);
}

static void test_pir_edge_between_ticks_gives_motion(void)
{
    static QEvt const pir = QEVT_INITIALIZER(PIR_EDGE_SIG);

    ao_host_ms(TBD_SECURITY_PERIOD_MS);   /* базовий рівень PIR */
    fake_platform_set_inputs(PLATFORM_IN_PIR, 1);
    QACTIVE_POST(AO_Security, &pir, NULL);   /* як Platform_IrqWake з EXTI0 */
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_MOTION));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_reads_mpu_every_20_ms_through_i2cbus);
    RUN_TEST(test_shock_after_baseline_gives_tamper);
    RUN_TEST(test_bus_error_counts_as_mpu_error);
    RUN_TEST(test_mpu_not_ready_no_bus_request);
    RUN_TEST(test_door_debounced_on_ticks);
    RUN_TEST(test_servo_moved_publication_holds_door);
    RUN_TEST(test_pir_edge_between_ticks_gives_motion);
    return UNITY_END();
}
