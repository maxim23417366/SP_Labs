/**
  * @file    test_ao_camera.c
  * @brief   ЛР5 (K05): AO Camera на qp_host разом зі справжніми I2cBus (порт шини — дубль OV7670) і
  *          Flash (W25Q64 з BUSY — busy_flash). Кадр по кроках — fake_camera (Platform_CameraStart /
  *          Search / Line / Finish); сам алгоритм DVP перевіряє test_camera_dvp.c. Lock — клієнт, що
  *          збирає CAPTURE_DONE; Console — fake_console (рядки CAM,…).
  */
#include "unity.h"
#include "ao_client.h"
#include "ao_camera.h"
#include "ao_flash.h"
#include "ao_host.h"
#include "ao_i2cbus.h"
#include "app.h"
#include "app_config.h"
#include "cam_test.h"
#include "camera.h"
#include "capture_gate.h"
#include "fake_camera.h"
#include "fake_console.h"
#include "fake_delay.h"
#include "fake_platform.h"
#include "frame_export.h"
#include "frame_store.h"
#include "frames.h"
#include "ov7670.h"
#include "busy_flash.h"
#include "sl_camera_link.h"

#include <string.h>

/* Lock для Camera — клієнт, що збирає CAPTURE_DONE */
static ao_client_t lock;
QActive * const AO_Lock = &lock.super;

/* ---- OV7670 на шині: SCCB ------------------------------------------------------- */

static struct
{
    dev_status_t st;          /* відповідь шини */
    uint8_t      pid;
    uint8_t      regs[256];
    unsigned     writes;
    uint32_t     t_reset_ms;  /* коли записано COM7 = 0x80 */
    uint32_t     t_clkrc_ms;  /* коли записано CLKRC */
    unsigned     fail_write;  /* 1… — цей запис поверне помилку */
} ov;

static dev_status_t p_write(uint8_t addr7, const uint8_t *data, size_t len)
{
    TEST_ASSERT_EQUAL_HEX8(OV7670_I2C_ADDR, addr7);
    TEST_ASSERT_EQUAL_UINT(2U, len);
    ov.writes++;
    if ((ov.fail_write != 0U) && (ov.writes == ov.fail_write))
    {
        return DEV_ERR_NACK;
    }
    if ((data[0] == OV7670_REG_COM7) && (data[1] == OV7670_COM7_RESET))
    {
        ov.t_reset_ms = Platform_Millis();
    }
    if (data[0] == OV7670_REG_CLKRC)
    {
        ov.t_clkrc_ms = Platform_Millis();
    }
    ov.regs[data[0]] = data[1];
    return ov.st;
}

static dev_status_t p_read(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len)
{
    (void)addr7;
    (void)reg;
    memset(data, 0, len);
    return DEV_ERR_PARAM;
}

static dev_status_t p_sccb(uint8_t addr7, uint8_t reg, uint8_t *val)
{
    TEST_ASSERT_EQUAL_HEX8(OV7670_I2C_ADDR, addr7);
    *val = (reg == OV7670_REG_PID) ? ov.pid : (reg == OV7670_REG_VER) ? OV7670_VER_VALUE : ov.regs[reg];
    return ov.st;
}

static dev_status_t p_probe(uint8_t addr7)
{
    (void)addr7;
    return ov.st;
}

static dev_status_t p_recover(void)
{
    return DEV_OK;
}

static const i2cbus_port_t s_bus = { p_write, p_read, p_sccb, p_probe, p_recover };

/* ---- допоміжне ------------------------------------------------------------------ */

static void start_aos(void)
{
    while (App_CaptureActive())
    {
        CaptureGate_End();
    }
    CaptureGate_Reset();
    ao_host_reset(40U, 16U);
    fake_console_start(3U, 32U);
    I2cBus_ctor(&s_bus);
    ao_host_start(AO_I2cBus, AO_PRIO_I2CBUS, 8U);
    ao_client_start(&lock, AO_PRIO_LOCK, 8U);
    Flash_ctor(&app_devices.flash);
    ao_host_start(AO_Flash, AO_PRIO_FLASH, 4U);
    Camera_ctor();
    ao_host_start(AO_Camera, AO_PRIO_CAMERA, 12U);
    (void)ao_host_run();
}

void setUp(void)
{
    fake_platform_reset();
    fake_platform.now_ms = 1000U;
    fake_camera_reset();
    fake_camera.next_line_us = 8360U;   /* крок лінії на стенді */
    fake_delay_reset();
    busy_flash_reset();
    memset(&ov, 0, sizeof(ov));
    ov.st = DEV_OK;
    ov.pid = OV7670_PID_VALUE;
    CamTest_Reset();
    FrameExport_Abort();
    memset(&app_devices, 0, sizeof(app_devices));
    busy_flash_erase_ms = 0U;
    busy_flash_program_ms = 0U;
    TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_init(&app_devices.flash, busy_flash_bus(), fake_delay_ms));
    app_devices.flash_status = DEV_OK;
    Frames_Init();
    busy_flash_erase_ms = 64U;
    busy_flash_program_ms = 1U;
    fake_delay_reset();
    start_aos();
    ao_host_ms(100U);   /* налаштування OV7670 при старті */
    fake_console_clear();
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, busy_flash_violations, "команда під час BUSY");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, fake_delay_calls, "AO чекав у затримці");
    TEST_ASSERT_FALSE_MESSAGE(App_CaptureActive(), "вікно зйомки лишилось відкритим");
}

static void request(uint32_t alarm_id)
{
    CaptureReqEvt *r = Q_NEW(CaptureReqEvt, CAPTURE_REQ_SIG);

    r->alarm_id = alarm_id;
    QACTIVE_POST(AO_Camera, &r->super, NULL);
    (void)ao_host_run();
}

static void cancel(uint32_t alarm_id)
{
    CaptureReqEvt *r = Q_NEW(CaptureReqEvt, CANCEL_SIG);

    r->alarm_id = alarm_id;
    QACTIVE_POST(AO_Camera, &r->super, NULL);
    (void)ao_host_run();
}

static void command(char const *text)
{
    LineEvt *l = Q_NEW(LineEvt, CAM_CMD_SIG);

    l->kind = (uint8_t)LINE_CMD;
    (void)strncpy(l->text, text, sizeof(l->text) - 1U);
    l->text[sizeof(l->text) - 1U] = '\0';
    QACTIVE_POST(AO_Camera, &l->super, NULL);
    (void)ao_host_run();
}

static CaptureDoneEvt const *last_done(void)
{
    TEST_ASSERT_TRUE(lock.n > 0U);
    TEST_ASSERT_EQUAL(CAPTURE_DONE_SIG, lock.got[lock.n - 1U].e.sig);
    return &lock.got[lock.n - 1U].cam;
}

static camera_stats_t cam_stats(void)
{
    camera_stats_t s;
    bool           pending;

    TEST_ASSERT_TRUE(SmartLock_CameraAoDiag(&s, &pending));
    return s;
}

/* ---- налаштування OV7670 ----------------------------------------------------------- */

static void test_startup_configures_ov7670_through_i2cbus_without_delay(void)
{
    size_t n;

    (void)ov7670_qqvga_rgb565_table(&n);
    TEST_ASSERT_EQUAL_UINT(n + 2U, ov.writes);                       /* COM7, CLKRC, таблиця */
    TEST_ASSERT_TRUE(ov.t_clkrc_ms - ov.t_reset_ms >= OV7670_RESET_DELAY_MS);   /* пауза — часовою подією */
    TEST_ASSERT_TRUE(CamTest_Ready());
    TEST_ASSERT_EQUAL_UINT32(0U, fake_delay_calls);
}

static void test_wrong_id_gives_init_error_and_alarm_capture_err(void)
{
    ov.pid = 0x00U;
    start_aos();
    ao_host_ms(10U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,init,status=wrong_id,pid=0x00,ver=0x73,"));
    TEST_ASSERT_FALSE(CamTest_Ready());
    request(7U);
    ao_host_ms(10U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_CAPTURE, last_done()->status);
    TEST_ASSERT_EQUAL_UINT32(7U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().capture_err);
}

/* Камеру не налаштовано при старті, потім вона відповіла: налаштування на льоту й одразу кадр
 * (тайм-аут налаштування не лишається взведеним у наступному стані) */
static void test_config_on_demand_then_capture_and_reg(void)
{
    ov.pid = 0x00U;
    start_aos();
    ao_host_ms(10U);
    ov.pid = OV7670_PID_VALUE;
    request(15U);
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
    CamTest_SetReady(false, Platform_Millis());
    command("CAM REG 12");
    ao_host_ms(200U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,reg,op=read,reg=0x12,"));
    ao_host_ms(TBD_CAMERA_OP_TIMEOUT_MS + TBD_CAMERA_SCCB_TIMEOUT_MS);   /* жодного запізнілого OP_TIMEOUT */
}

static void test_failed_table_write_names_register(void)
{
    ov.writes = 0U;
    ov.fail_write = 5U;   /* COM7, CLKRC, 3 рядки таблиці, 5-й запис — рядок таблиці 3 */
    start_aos();
    ao_host_ms(100U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,init,status=nack,"));
    TEST_ASSERT_TRUE(fake_console_has("failed_reg=0x04"));   /* REG_COM1 — третій рядок таблиці */
}

/* ---- кадр тривоги ------------------------------------------------------------------ */

static void test_alarm_frame_is_captured_by_lines_and_stored_through_flash(void)
{
    frame_header_t h;
    static uint8_t back[CAMERA_FRAME_BYTES];
    camera_ao_stats_t a;
    uint32_t id0 = Frames_Store()->next_id;

    request(42U);
    TEST_ASSERT_EQUAL_UINT(0U, lock.n);   /* не чекаємо всередині кроку */
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
    TEST_ASSERT_EQUAL_UINT32(42U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(id0, last_done()->frame_id);
    TEST_ASSERT_EQUAL_UINT32(id0 + 1U, Frames_Store()->next_id);
    TEST_ASSERT_TRUE(fake_console_has("CAM,photo,event=42,status=ok,cap=ok,"));

    /* Кадр у W25Q64 з тим самим seq події */
    TEST_ASSERT_EQUAL_INT(DEV_OK, frame_store_read(Frames_Store(), id0, &h, back, sizeof(back)));
    TEST_ASSERT_EQUAL_UINT32(42U, h.event_seq);
    TEST_ASSERT_EQUAL_UINT32(CAMERA_FRAME_BYTES, h.data_len);

    /* Одна лінія — один крок; між лініями камера спала (LINE_DUE), вікно — одне */
    Camera_AoStats(&a);
    TEST_ASSERT_EQUAL_UINT32(CAMERA_HEIGHT, a.line_steps);
    TEST_ASSERT_EQUAL_UINT32(CAMERA_HEIGHT - 1U, a.line_due);
    TEST_ASSERT_EQUAL_UINT32(1U, CaptureGate_Stats()->windows);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().accepted);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().stored);
}

static void test_lines_follow_line_due_not_a_busy_loop(void)
{
    request(5U);
    ao_host_ms(1U);
    /* Перша лінія — одразу після VSYNC; далі ≈ 7 тіків сну між лініями: за 70 мс ≈ 10 ліній, а не всі */
    ao_host_ms(70U);
    TEST_ASSERT_TRUE(fake_camera.lines_read >= 9U);
    TEST_ASSERT_TRUE(fake_camera.lines_read <= 12U);
    TEST_ASSERT_TRUE(App_CaptureActive());
    ao_host_ms(4000U);
    TEST_ASSERT_FALSE(App_CaptureActive());
}

static void test_no_estimate_means_next_line_right_away(void)
{
    camera_ao_stats_t a;

    fake_camera.next_line_us = 0U;
    request(5U);
    ao_host_ms(3000U);
    Camera_AoStats(&a);
    TEST_ASSERT_EQUAL_UINT32(CAMERA_HEIGHT - 1U, a.line_chunk);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
}

static void test_vsync_search_is_split_into_short_steps(void)
{
    camera_ao_stats_t a;

    fake_platform.cycles_step = 100U;   /* кожне читання часу — +100 мкс */
    fake_camera.search_polls = 50U;
    request(9U);
    ao_host_ms(4000U);
    Camera_AoStats(&a);
    TEST_ASSERT_TRUE(a.search_steps > 5U);   /* порціями по ≤ 500 мкс, а не одним кроком */
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
}

static void test_vsync_timeout_is_capture_error(void)
{
    fake_camera.status = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
    fake_camera.search_polls = 3U;
    request(11U);
    ao_host_ms(100U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_CAPTURE, last_done()->status);
    TEST_ASSERT_TRUE(fake_console_has("CAM,photo,event=11,status=capture_err,cap=vsync_timeout,"));
    TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_Stats()->windows);   /* кадр не почався — вікна не було */
}

static void test_line_error_closes_window_and_reports_capture_err(void)
{
    fake_camera.fail_at_line = 10U;
    request(12U);
    ao_host_ms(1000U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_CAPTURE, last_done()->status);
    TEST_ASSERT_TRUE(fake_console_has("cap=href_timeout"));
    TEST_ASSERT_FALSE(App_CaptureActive());
}

static void test_store_error_when_flash_absent(void)
{
    Frames_Store()->next_id = 1U;
    app_devices.flash_status = DEV_ERR_NACK;
    Frames_Init();   /* Flash немає: кадри не змонтовано */
    request(13U);
    ao_host_ms(3000U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_STORE, last_done()->status);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().store_err);
}

static void test_second_alarm_while_frame_in_flight_is_rejected(void)
{
    request(20U);
    request(21U);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(21U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_REJECTED, last_done()->status);
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT(2U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(20U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().rejected);
}

static void test_cancel_mid_frame_stops_without_result_and_late_events_are_ignored(void)
{
    camera_ao_stats_t a;

    request(30U);
    ao_host_ms(100U);
    TEST_ASSERT_TRUE(App_CaptureActive());
    cancel(30U);
    TEST_ASSERT_FALSE(App_CaptureActive());
    ao_host_ms(2000U);   /* запізнілий LINE_DUE / CHUNK в idle — нічого */
    TEST_ASSERT_EQUAL_UINT(0U, lock.n);
    Camera_AoStats(&a);
    TEST_ASSERT_EQUAL_UINT32(1U, a.cancelled);
    request(31U);        /* камера знову вільна */
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT32(31U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
}

static void test_cancel_while_storing_and_foreign_cancel(void)
{
    request(40U);
    cancel(99U);          /* чужий ID — нічого */
    ao_host_ms(1100U);    /* кадр знято, іде запис */
    TEST_ASSERT_FALSE(App_CaptureActive());
    cancel(40U);
    ao_host_ms(3000U);
    TEST_ASSERT_EQUAL_UINT(0U, lock.n);
}

/* ---- команди CAM … ------------------------------------------------------------------ */

static void test_alarm_during_cam_test_waits_and_then_runs(void)
{
    fake_platform.now_ms += TBD_CAMERA_AEC_SETTLE_MS;   /* AEC уже зійшовся */
    command("CAM TEST");
    request(50U);                         /* камера зайнята командою: запит чекає */
    TEST_ASSERT_EQUAL_UINT(0U, lock.n);
    command("CAM PATTERN");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=pattern,reason=capture"));
    ao_host_ms(1500U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,result,status=ok,bytes=38400,lines=120,short=0,"));
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(50U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
    TEST_ASSERT_EQUAL_UINT32(1U, cam_stats().deferred);
}

static void test_cam_test_waits_for_aec_by_time_event(void)
{
    command("CAM TEST");
    ao_host_ms(TBD_CAMERA_AEC_SETTLE_MS / 2U);
    TEST_ASSERT_FALSE(fake_console_has("CAM,result"));
    ao_host_ms(TBD_CAMERA_AEC_SETTLE_MS + 2000U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,result,status=ok,"));
    TEST_ASSERT_TRUE(fake_console_has(",settle_ms="));
}

static void test_cancelled_deferred_alarm_is_dropped(void)
{
    fake_platform.now_ms += TBD_CAMERA_AEC_SETTLE_MS;
    command("CAM TEST");
    request(60U);
    cancel(60U);
    ao_host_ms(5000U);
    TEST_ASSERT_EQUAL_UINT(0U, lock.n);
}

static void test_pattern_skip_and_export(void)
{
    command("CAM EXPORT");
    TEST_ASSERT_TRUE(fake_console_has("CAM,export,status=no_frame"));
    command("CAM PATTERN");
    TEST_ASSERT_TRUE(fake_console_has("CAM,pattern,bytes=38400,crc=0x"));
    command("CAM SKIP");
    TEST_ASSERT_TRUE(fake_console_has("CAM,skip,mode=0"));
    command("CAM SKIP 2");
    TEST_ASSERT_TRUE(fake_console_has("CAM,skip,status=param"));
    command("CAM SKIP 1");
    TEST_ASSERT_TRUE(fake_console_has("CAM,skip,mode=1"));
    command("CAM PATTERN");
    TEST_ASSERT_TRUE(fake_console_has("CAM,pattern,bytes=9600,crc=0x"));
    command("CAM EXPORT");
    TEST_ASSERT_TRUE(FrameExport_Busy());
    command("CAM EXPORT");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=export,reason=export"));
    command("CAM PATTERN");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=pattern,reason=export"));
    command("CAM TEST");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=test,reason=export"));
    command("CAM LOAD 1");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=load,reason=export"));
    command("CAM FOO");
    TEST_ASSERT_TRUE(fake_console_has("ERR,cmd=unknown"));
    FrameExport_Abort();
}

static void test_alarm_waits_for_export_then_runs(void)
{
    command("CAM PATTERN");
    command("CAM EXPORT");
    TEST_ASSERT_TRUE(FrameExport_Busy());
    request(70U);
    request(71U);                 /* другий, поки перший чекає, — REJECTED */
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_REJECTED, last_done()->status);
    ao_host_ms(200U);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);   /* експорт ще йде */
    FrameExport_Abort();          /* експорт закінчився */
    ao_host_ms(5000U);
    TEST_ASSERT_EQUAL_UINT(2U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(70U, last_done()->event_id);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
}

static void test_cam_load_reads_stored_frame_back(void)
{
    uint32_t id = Frames_Store()->next_id;

    request(80U);
    ao_host_ms(4000U);
    command("CAM PATTERN");   /* буфер зіпсовано */
    command("CAM LOAD x");
    TEST_ASSERT_TRUE(fake_console_has("CAM,load,frame=0,status=param,"));
    fake_console_clear();
    {
        char cmd[24];

        (void)snprintf(cmd, sizeof(cmd), "CAM LOAD %lu", (unsigned long)id);
        command(cmd);
    }
    ao_host_ms(500U);
    TEST_ASSERT_TRUE(fake_console_has(",status=ok,event=80,w=160,h=120,len=38400,"));
    command("CAM LOAD 999");
    ao_host_ms(500U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,load,frame=999,status=no_frame,"));
}

static void test_cam_reg_read_and_write_through_i2cbus(void)
{
    command("CAM REG 12");
    ao_host_ms(5U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,reg,op=read,reg=0x12,val=0x"));
    command("CAM REG 6B 4A");
    ao_host_ms(5U);
    TEST_ASSERT_TRUE(fake_console_has("CAM,reg,op=write,reg=0x6B,val=0x4A,status=ok"));
    command("CAM REG zz");
    TEST_ASSERT_TRUE(fake_console_has("CAM,reg,status=param"));
    command("CAM REG 12 1FF");
    TEST_ASSERT_TRUE(fake_console_has("CAM,reg,status=param"));
}

static void test_command_while_alarm_frame_is_busy(void)
{
    request(90U);
    command("CAM REG 12");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=reg,reason=capture"));
    command("CAM SKIP 1");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=skip,reason=capture"));
    command("CAM EXPORT");
    TEST_ASSERT_TRUE(fake_console_has("CAM,busy,op=export,reason=capture"));
    ao_host_ms(4000U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_OK, last_done()->status);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_startup_configures_ov7670_through_i2cbus_without_delay);
    RUN_TEST(test_wrong_id_gives_init_error_and_alarm_capture_err);
    RUN_TEST(test_config_on_demand_then_capture_and_reg);
    RUN_TEST(test_failed_table_write_names_register);
    RUN_TEST(test_alarm_frame_is_captured_by_lines_and_stored_through_flash);
    RUN_TEST(test_lines_follow_line_due_not_a_busy_loop);
    RUN_TEST(test_no_estimate_means_next_line_right_away);
    RUN_TEST(test_vsync_search_is_split_into_short_steps);
    RUN_TEST(test_vsync_timeout_is_capture_error);
    RUN_TEST(test_line_error_closes_window_and_reports_capture_err);
    RUN_TEST(test_store_error_when_flash_absent);
    RUN_TEST(test_second_alarm_while_frame_in_flight_is_rejected);
    RUN_TEST(test_cancel_mid_frame_stops_without_result_and_late_events_are_ignored);
    RUN_TEST(test_cancel_while_storing_and_foreign_cancel);
    RUN_TEST(test_alarm_during_cam_test_waits_and_then_runs);
    RUN_TEST(test_cam_test_waits_for_aec_by_time_event);
    RUN_TEST(test_cancelled_deferred_alarm_is_dropped);
    RUN_TEST(test_pattern_skip_and_export);
    RUN_TEST(test_alarm_waits_for_export_then_runs);
    RUN_TEST(test_cam_load_reads_stored_frame_back);
    RUN_TEST(test_cam_reg_read_and_write_through_i2cbus);
    RUN_TEST(test_command_while_alarm_frame_is_busy);
    return UNITY_END();
}
