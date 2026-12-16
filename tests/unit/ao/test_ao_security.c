/**
  * @file    test_ao_security.c
  * @brief   ЛР5 (K04): AO Security на qp_host разом зі справжнім AO I2cBus (порт шини — дубль):
  *          період 20 мс, MPU-6050 подією BUS_REQ / BUS_DONE, TAMPER, геркон, PIR з EXTI, рух серво.
  *          Логіку порогів перевіряє test_sl_security.c; тут — як AO її виконує. Lock не стартує:
  *          події — у кільці event_queue.c.
  */
#include "unity.h"
#include "smartlock_hooks.h"
#include "ao_host.h"
#include "ao_i2cbus.h"
#include "ao_security.h"
#include "app.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "fake_console.h"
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
    uint8_t      regs[128];   /* K06: регістри для нагляду (WHO_AM_I, PWR_MGMT_1) */
    unsigned     writes;
    unsigned     reg_reads;
} bus;

static dev_status_t p_write(uint8_t addr7, const uint8_t *data, size_t len)
{
    TEST_ASSERT_EQUAL_HEX8(MPU6050_I2C_ADDR, addr7);
    TEST_ASSERT_EQUAL_UINT(2U, len);
    bus.writes++;
    if (bus.st == DEV_OK)
    {
        bus.regs[data[0] & 0x7FU] = data[1];
    }
    return bus.st;
}

static dev_status_t p_read(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len)
{
    TEST_ASSERT_EQUAL_HEX8(MPU6050_I2C_ADDR, addr7);
    if (len == 1U)   /* K06: нагляд — один регістр */
    {
        bus.reg_reads++;
        data[0] = bus.regs[reg & 0x7FU];
        return bus.st;
    }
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
    ao_host_reset(16U, 8U);
    fake_console_start(3U, 16U);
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

/* ---- I2cBus, що не відповідає (зайнята довгою операцією): об'єкт AO_I2cBus — з іншою машиною ---- */

static struct
{
    unsigned reqs;
    uint16_t tag;
    uint8_t  reg;
    uint8_t  len;
} held;

static QState sink_serving(QActive * const me, QEvt const * const e)
{
    if (e->sig == BUS_REQ_SIG)
    {
        held.reqs++;
        held.tag = Q_EVT_CAST(BusReqEvt)->tag;
        held.reg = Q_EVT_CAST(BusReqEvt)->reg;
        held.len = Q_EVT_CAST(BusReqEvt)->len;
        return Q_HANDLED();
    }
    return Q_SUPER(&QHsm_top);
    (void)me;
}

static QState sink_initial(QActive * const me, void const * const par)
{
    (void)par;
    return Q_TRAN(&sink_serving);
    (void)me;
}

static void start_with_silent_bus(void)
{
    memset(&held, 0, sizeof(held));
    ao_host_reset(16U, 4U);
    QActive_ctor(AO_I2cBus, Q_STATE_CAST(&sink_initial));
    ao_host_start(AO_I2cBus, AO_PRIO_I2CBUS, 8U);
    Security_ctor();
    ao_host_start(AO_Security, AO_PRIO_SECURITY, 8U);
    (void)ao_host_run();
}

static void reply_held(void)
{
    BusDoneEvt * const d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);

    d->tag = held.tag;
    d->st = DEV_OK;
    d->len = MPU6050_SAMPLE_LEN;
    memset(d->data, 0, sizeof(d->data));
    QACTIVE_POST(AO_Security, &d->super, NULL);
    (void)ao_host_run();
}

static void test_no_second_request_while_bus_silent(void)
{
    start_with_silent_bus();
    ao_host_ms(TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, held.reqs);
    ao_host_ms(3U * TBD_SECURITY_PERIOD_MS);   /* 3 TICK без відповіді — помилка MPU */
    TEST_ASSERT_EQUAL_UINT32(1U, stats().bus_errors);
    TEST_ASSERT_EQUAL_UINT32(1U, SlSecurity_MpuErrors());
    ao_host_ms(20U * TBD_SECURITY_PERIOD_MS);   /* ≈ вікно зйомки: шина досі мовчить */
    TEST_ASSERT_EQUAL_UINT(1U, held.reqs);      /* у черзі I2cBus — лише перший запит */
    TEST_ASSERT_EQUAL_UINT32(1U, stats().bus_errors);   /* помилку зараховано один раз */
    TEST_ASSERT_EQUAL_UINT32(1U, stats().bus_requests);

    reply_held();                               /* запізнілий BUS_DONE звільняє шину */
    TEST_ASSERT_EQUAL_UINT32(1U, SlSecurity_MpuErrors());   /* запізнілий зразок не взято */
    ao_host_ms(TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(2U, held.reqs);      /* і читання MPU відновилось */
}

static void test_door_read_while_bus_silent(void)
{
    start_with_silent_bus();
    ao_host_ms(TBD_DOOR_DEBOUNCE_MS + 4U * TBD_SECURITY_PERIOD_MS);   /* шина мовчить, Security у reading */
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_DOOR_CLOSED));
    fake_platform_set_inputs(PLATFORM_IN_DOOR, 1);   /* відчинили, поки шина мовчить */
    ao_host_ms(TBD_DOOR_DEBOUNCE_MS + 2U * TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_DOOR_OPEN));
    TEST_ASSERT_EQUAL_UINT(1U, held.reqs);
    reply_held();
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

/* bsp.c: поки подія-пробудження в черзі, нову EXTI не ставить; AO знімає позначку перед проходом */
static unsigned s_taken[2];

void SmartLock_IrqEdgeTaken(uint8_t which)
{
    TEST_ASSERT_TRUE(which < 2U);
    s_taken[which]++;
}

static void test_pir_edge_between_ticks_gives_motion(void)
{
    static QEvt const pir = QEVT_INITIALIZER(PIR_EDGE_SIG);

    s_taken[SL_IRQ_EDGE_SECURITY] = 0U;
    ao_host_ms(TBD_SECURITY_PERIOD_MS);   /* базовий рівень PIR */
    fake_platform_set_inputs(PLATFORM_IN_PIR, 1);
    QACTIVE_POST(AO_Security, &pir, NULL);   /* як Platform_IrqWake з EXTI0 */
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(1U, take(SL_EV_MOTION));
    TEST_ASSERT_EQUAL_UINT(1U, s_taken[SL_IRQ_EDGE_SECURITY]);
    TEST_ASSERT_EQUAL_UINT(0U, s_taken[SL_IRQ_EDGE_BUTTONS]);
}

/* ---- K06: нагляд за MPU-6050 (App_SensorService ЛР3–ЛР4) через I2cBus ---------------- */

static const dev_i2c_bus_t s_dummy_bus;   /* лише «датчик був на старті»: обмін іде через I2cBus */

static void with_mpu(void)
{
    app_devices.mpu.bus = &s_dummy_bus;
    bus.regs[MPU6050_REG_WHO_AM_I] = MPU6050_WHO_AM_I_VALUE;
    bus.regs[MPU6050_REG_PWR_MGMT_1] = MPU6050_PWR_CLK_PLL_XGYRO;
    fake_console_clear();
}

static void test_supervision_check_ok_prints_nothing(void)
{
    with_mpu();
    ao_host_ms(3U * TBD_MPU_RETRY_MS);
    TEST_ASSERT_TRUE(bus.reg_reads >= 2U);
    TEST_ASSERT_EQUAL_UINT(0U, bus.writes);
    TEST_ASSERT_FALSE(fake_console_has("MPU,"));
    TEST_ASSERT_EQUAL_INT(DEV_OK, app_devices.mpu_status);
}

static void test_sensor_reset_gives_fault_then_recover_with_motion_int(void)
{
    with_mpu();
    app_devices.mpu.mot_thr = 10U;
    app_devices.mpu.mot_dur = 1U;
    ao_host_ms(TBD_MPU_RETRY_MS);
    bus.regs[MPU6050_REG_PWR_MGMT_1] = 0x40U;   /* датчик перезапустився */
    for (unsigned t = 0U; (t < (TBD_MPU_RETRY_MS + TBD_SECURITY_PERIOD_MS)) && !fake_console_has("MPU,FAULT"); t++)
    {
        ao_host_ms(1U);
    }
    TEST_ASSERT_TRUE(fake_console_has("MPU,FAULT,err="));
    TEST_ASSERT_TRUE(fake_console_has(",note=sensor_reset"));
    TEST_ASSERT_EQUAL_INT(DEV_ERR_STATE, app_devices.mpu_status);   /* SlSecurity бачить збій до відновлення */
    TEST_ASSERT_FALSE(fake_console_has("MPU,RECOVER"));
    ao_host_ms(TBD_MPU_RETRY_MS + TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_TRUE(fake_console_has("MPU,RECOVER,ok,n=1"));
    TEST_ASSERT_EQUAL_INT(DEV_OK, app_devices.mpu_status);
    TEST_ASSERT_EQUAL_HEX8(MPU6050_INT_MOT, bus.regs[MPU6050_REG_INT_ENABLE]);   /* детектор руху знову */
    TEST_ASSERT_EQUAL_HEX8(10U, bus.regs[MPU6050_REG_MOT_THR]);
    TEST_ASSERT_EQUAL_UINT(8U, bus.writes);   /* 3 init + 5 детектора руху */
}

/* Шина зайнята довше за 3 TICK (кадр камери), відповідь на перевірку — успішна: це не збій датчика */
static void test_late_ok_reply_to_check_is_not_fault(void)
{
    unsigned answered = 0U;
    bool     checked = false;

    start_with_silent_bus();
    with_mpu();
    for (unsigned t = 0U; (t < (2U * TBD_MPU_RETRY_MS)) && !checked; t++)
    {
        ao_host_ms(1U);
        if (held.reqs == answered)
        {
            continue;
        }
        answered = held.reqs;
        if ((held.len == 1U) && (held.reg == MPU6050_REG_PWR_MGMT_1))
        {
            BusDoneEvt * const d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);

            ao_host_ms(5U * TBD_SECURITY_PERIOD_MS);   /* довше за TBD_SECURITY_BUS_TICKS */
            d->tag = held.tag;
            d->st = DEV_OK;
            d->len = 1U;
            d->data[0] = MPU6050_PWR_CLK_PLL_XGYRO;
            QACTIVE_POST(AO_Security, &d->super, NULL);
            (void)ao_host_run();
            checked = true;
        }
        else
        {
            reply_held();
        }
    }
    TEST_ASSERT_TRUE(checked);
    TEST_ASSERT_FALSE(fake_console_has("MPU,"));
    TEST_ASSERT_EQUAL_INT(DEV_OK, app_devices.mpu_status);
}

static void test_recover_error_printed_once(void)
{
    with_mpu();
    app_devices.mpu_status = DEV_ERR_NACK;
    bus.regs[MPU6050_REG_WHO_AM_I] = 0x00U;   /* інший чип */
    ao_host_ms(4U * TBD_MPU_RETRY_MS);
    TEST_ASSERT_TRUE(fake_console_has("MPU,RECOVER,err="));
    TEST_ASSERT_EQUAL_INT(DEV_ERR_ID, app_devices.mpu_status);
    fake_console_clear();
    ao_host_ms(3U * TBD_MPU_RETRY_MS);
    TEST_ASSERT_FALSE(fake_console_has("MPU,RECOVER"));   /* та сама помилка — не повторюється */
    bus.regs[MPU6050_REG_WHO_AM_I] = MPU6050_WHO_AM_I_VALUE;
    ao_host_ms(TBD_MPU_RETRY_MS + TBD_SECURITY_PERIOD_MS);
    TEST_ASSERT_TRUE(fake_console_has("MPU,RECOVER,ok,n="));
}

static void test_no_mpu_on_start_means_bus_only(void)
{
    fake_console_clear();
    ao_host_ms(3U * TBD_MPU_RETRY_MS);
    TEST_ASSERT_EQUAL_UINT(0U, bus.reg_reads);
    TEST_ASSERT_EQUAL_UINT(0U, bus.writes);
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
    RUN_TEST(test_no_second_request_while_bus_silent);
    RUN_TEST(test_supervision_check_ok_prints_nothing);
    RUN_TEST(test_sensor_reset_gives_fault_then_recover_with_motion_int);
    RUN_TEST(test_late_ok_reply_to_check_is_not_fault);
    RUN_TEST(test_recover_error_printed_once);
    RUN_TEST(test_no_mpu_on_start_means_bus_only);
    RUN_TEST(test_door_read_while_bus_silent);
    return UNITY_END();
}
