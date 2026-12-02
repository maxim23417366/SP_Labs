/**
  * @file    test_capture_gate.c
  * @brief   ЛР4 (K04): вікно зйомки кадру (capture_gate.c). Поки відкрите, проходи logger, env,
  *          storage і cmd нічого не починають, а buttons / security / fsm працюють; після
  *          закриття відкладена робота виконується. Хуки ОС (App_CaptureBegin / End) — раз на
  *          вікно, парно; CamTest_Capture відкриває вікно лише навколо читання ліній.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "capture_gate.h"
#include "cam_test.h"
#include "cmd.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_app_os.h"
#include "fake_camera.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_sensors.h"
#include "perf.h"
#include "sched.h"
#include "sl_buttons.h"
#include "sl_env.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "sl_security.h"
#include "ov7670.h"
#include "smartlock_hooks.h"

static char out[8192];

static const char *capture(void (*fn)(void))
{
  FILE *tmp = tmpfile();
  int saved;
  size_t n = 0U;

  out[0] = '\0';
  if (tmp == NULL) { return out; }
  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  fn();
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(out, 1U, sizeof(out) - 1U, tmp);
  out[n] = '\0';
  fclose(tmp);
  return out;
}

void setUp(void)
{
  fake_platform_reset();
  fake_app_os_reset();
  fake_i2c_reset();
  fake_camera_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status  = DEV_ERR_NACK;
  app_devices.baro_status = DEV_ERR_NACK;
  CaptureGate_Reset();
  Perf_Init();
  Sched_Init();
  App_SensorServiceReset();
  SmartLock_JournalInit();
  SmartLock_FsmInit();
  SmartLock_ButtonsInit();
  SmartLock_SecurityInit();
  SmartLock_EnvInit();
  AppTasks_Init();
  CamTest_Reset();
  Evt_Init();
}

void tearDown(void)
{
  CaptureGate_Reset();
}

static void run_logger(void) { (void)AppTasks_LoggerPass(); }
static void run_cmd(void)    { (void)AppTasks_CmdPass(); }
static void run_storage(void) { (void)AppTasks_StoragePass(); }

/* ---- прапорець і хуки ОС ------------------------------------------------------------- */

static void test_begin_end_set_flag_and_call_os_hooks_once_per_window(void)
{
  TEST_ASSERT_FALSE(App_CaptureActive());
  CaptureGate_Begin();
  TEST_ASSERT_TRUE(App_CaptureActive());
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_begins);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_ends);

  CaptureGate_Begin();                                   /* вкладений: вікно не розтягується */
  CaptureGate_End();
  TEST_ASSERT_TRUE(App_CaptureActive());                 /* зовнішнє ще відкрите */
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_begins);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_ends);

  CaptureGate_End();
  TEST_ASSERT_FALSE(App_CaptureActive());
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_ends);
  TEST_ASSERT_EQUAL_INT(0, fake_app_os.capture_depth);
  TEST_ASSERT_EQUAL_INT(1, fake_app_os.capture_max_depth);
  TEST_ASSERT_EQUAL_UINT32(1U, CaptureGate_Stats()->windows);
  TEST_ASSERT_EQUAL_INT(0, fake_app_os.depth);           /* секції парні */
}

static void test_end_without_begin_does_nothing(void)
{
  CaptureGate_End();
  TEST_ASSERT_FALSE(App_CaptureActive());
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_ends);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_LOGGER]);
}

static void test_end_wakes_tasks_that_waited_for_the_window(void)
{
  CaptureGate_Begin();
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_STORAGE]);
  CaptureGate_End();
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.wakes[APP_TASK_STORAGE]);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.wakes[APP_TASK_LOGGER]);
}

static void test_defers_counts_only_inside_window_and_ignores_bad_task(void)
{
  TEST_ASSERT_FALSE(CaptureGate_Defers(CAPG_ENV));
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_Stats()->deferred[CAPG_ENV]);
  CaptureGate_Begin();
  TEST_ASSERT_TRUE(CaptureGate_Defers(CAPG_ENV));
  TEST_ASSERT_TRUE(CaptureGate_Defers(CAPG_ENV));
  TEST_ASSERT_TRUE(CaptureGate_Defers(CAPG_COUNT));      /* чужий номер: відкласти, не рахувати */
  TEST_ASSERT_EQUAL_UINT32(2U, CaptureGate_Stats()->deferred[CAPG_ENV]);
  CaptureGate_End();
}

/* ---- проходи задач ------------------------------------------------------------------- */

static void test_logger_defers_evt_and_resumes_after_window(void)
{
  const char *o;

  Evt_Log("probe_a");
  Evt_Log("probe_b");
  CaptureGate_Begin();
  o = capture(run_logger);
  TEST_ASSERT_EQUAL_STRING("", o);                       /* нічого не надруковано */
  TEST_ASSERT_FALSE(AppTasks_LoggerPass());
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(7)->polls);    /* відкладений прохід не рахується у STAT */
  TEST_ASSERT_EQUAL_UINT32(2U, CaptureGate_Stats()->deferred[CAPG_LOGGER]);
  CaptureGate_End();

  o = capture(run_logger);
  TEST_ASSERT_NOT_NULL(strstr(o, "name=probe_a"));
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(7)->polls);
}

static void test_logger_keeps_64bit_time_alive_while_deferred(void)
{
  uint32_t calls0 = fake_platform.cycles_calls;

  CaptureGate_Begin();
  (void)AppTasks_LoggerPass();
  CaptureGate_End();
  TEST_ASSERT_TRUE(fake_platform.cycles_calls > calls0);   /* Perf_TimeKeep() читає DWT */
}

static void test_env_defers_dht11_and_mpu_service_and_resumes_after_window(void)
{
  size_t n0;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  n0 = fake_i2c_log_count();
  fake_platform.now_ms = TBD_PERIOD_ENV_US / 1000U;
  fake_platform_dht_values(40U, 21U);

  CaptureGate_Begin();
  TEST_ASSERT_FALSE(AppTasks_EnvPass());
  TEST_ASSERT_EQUAL_UINT32(0U, fake_platform.dht_calls);       /* ні DHT11 … */
  TEST_ASSERT_EQUAL_size_t(n0, fake_i2c_log_count());          /* … ні I2C: ні BMP180, ні нагляду */
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(3)->polls);
  CaptureGate_End();

  (void)AppTasks_EnvPass();                                    /* період не зсунувся: «борг» віддано одразу */
  TEST_ASSERT_EQUAL_UINT32(1U, fake_platform.dht_calls);
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(3)->polls);
}

static void test_storage_defers_journal_write_and_never_reports_pending_in_window(void)
{
  TEST_ASSERT_NOT_EQUAL(SL_LOG_ID_NONE, SmartLock_LogEvent(SL_LOG_MOTION, 0U));
  TEST_ASSERT_TRUE(AppTasks_StoragePending());

  CaptureGate_Begin();
  TEST_ASSERT_FALSE(AppTasks_StoragePending());          /* інакше цикл storage крутився б без сну */
  TEST_ASSERT_FALSE(AppTasks_StoragePass());
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(5)->polls);
  TEST_ASSERT_EQUAL_UINT32(1U, CaptureGate_Stats()->deferred[CAPG_STORAGE]);
  CaptureGate_End();

  TEST_ASSERT_TRUE(AppTasks_StoragePending());           /* запис нікуди не дівся */
  (void)capture(run_storage);
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(5)->polls);
}

static void test_cmd_defers_commands_and_keeps_bytes_for_after_window(void)
{
  const char *o;

  fake_platform.uart_rx = "PING 7\r";
  CaptureGate_Begin();
  o = capture(run_cmd);
  TEST_ASSERT_EQUAL_STRING("", o);
  TEST_ASSERT_EQUAL_size_t(0U, fake_platform.uart_pos);        /* байти не прочитано */
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(6)->polls);
  TEST_ASSERT_EQUAL_UINT32(1U, CaptureGate_Stats()->deferred[CAPG_CMD]);
  CaptureGate_End();

  o = capture(run_cmd);
  TEST_ASSERT_NOT_NULL(strstr(o, "PONG seq=7"));
}

static void test_fsm_buttons_and_security_keep_running_in_window(void)
{
  size_t n0;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  n0 = fake_i2c_log_count();
  fake_platform.now_ms = 100U;
  CaptureGate_Begin();

  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_MOTION, 0U));
  (void)AppTasks_FsmPass();
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(0)->polls);          /* fsm забрала подію */
  (void)AppTasks_ButtonsPass();
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(1)->polls);
  fake_platform.now_ms = 120U;
  (void)AppTasks_SecurityPass();
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(2)->polls);
  TEST_ASSERT_TRUE(fake_i2c_log_count() > n0);                 /* MPU-6050 читається і в вікні */
  (void)AppTasks_SecurityEdgePass();
  TEST_ASSERT_EQUAL_UINT32(2U, Sched_Task(2)->polls);

  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_Stats()->deferred[CAPG_LOGGER] +
                               CaptureGate_Stats()->deferred[CAPG_ENV] +
                               CaptureGate_Stats()->deferred[CAPG_STORAGE] +
                               CaptureGate_Stats()->deferred[CAPG_CMD]);
  CaptureGate_End();
}

/* ---- CamTest_Capture: вікно лише навколо читання ліній ---------------------------------- */

static unsigned active_in_capture;
static unsigned begins_in_capture;
static void on_capture(void)
{
  active_in_capture += App_CaptureActive() ? 1U : 0U;
  begins_in_capture = fake_app_os.capture_begins;
}

static void run_capture(void)
{
  platform_cam_status_t st;
  platform_cam_result_t r;

  (void)CamTest_Capture(&st, &r);
}

static void test_capture_opens_window_only_around_line_reading(void)
{
  uint8_t *r = fake_i2c_add_device(OV7670_I2C_ADDR);

  r[OV7670_REG_PID] = OV7670_PID_VALUE;
  r[OV7670_REG_VER] = OV7670_VER_VALUE;
  fake_camera.on_capture = on_capture;
  active_in_capture = 0U;

  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT(1U, fake_camera.calls);
  TEST_ASSERT_EQUAL_UINT(1U, active_in_capture);               /* усередині захоплення — відкрите */
  TEST_ASSERT_EQUAL_UINT(1U, begins_in_capture);
  TEST_ASSERT_FALSE(App_CaptureActive());                      /* після — закрите: запис у Flash поза вікном */
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_ends);

  fake_camera.status = PLATFORM_CAM_ERR_SHORT_FRAME;           /* помилка захоплення вікно теж закриває */
  (void)capture(run_capture);
  TEST_ASSERT_FALSE(App_CaptureActive());
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.capture_ends);
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.capture_begins);
}

static void test_capture_without_camera_never_opens_window(void)
{
  (void)capture(run_capture);                                  /* SCCB мовчить: кадру немає */
  TEST_ASSERT_EQUAL_UINT(0U, fake_camera.calls);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_begins);
  TEST_ASSERT_FALSE(App_CaptureActive());
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_begin_end_set_flag_and_call_os_hooks_once_per_window);
  RUN_TEST(test_end_without_begin_does_nothing);
  RUN_TEST(test_end_wakes_tasks_that_waited_for_the_window);
  RUN_TEST(test_defers_counts_only_inside_window_and_ignores_bad_task);
  RUN_TEST(test_logger_defers_evt_and_resumes_after_window);
  RUN_TEST(test_logger_keeps_64bit_time_alive_while_deferred);
  RUN_TEST(test_env_defers_dht11_and_mpu_service_and_resumes_after_window);
  RUN_TEST(test_storage_defers_journal_write_and_never_reports_pending_in_window);
  RUN_TEST(test_cmd_defers_commands_and_keeps_bytes_for_after_window);
  RUN_TEST(test_fsm_buttons_and_security_keep_running_in_window);
  RUN_TEST(test_capture_opens_window_only_around_line_reading);
  RUN_TEST(test_capture_without_camera_never_opens_window);
  return UNITY_END();
}
