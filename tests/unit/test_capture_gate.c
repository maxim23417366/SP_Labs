/**
  * @file    test_capture_gate.c
  * @brief   ЛР4 (K04): вікно зйомки кадру (capture_gate.c). Поки відкрите, проходи logger, env,
  *          storage і cmd нічого не починають, а buttons / security / fsm працюють; після
  *          закриття відкладена робота виконується. Хуки ОС (App_CaptureBegin / End) — раз на
  *          вікно, парно; CamTest_Capture відкриває вікно лише навколо читання ліній.
  */
#include <stdbool.h>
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

static const char *line_cmd;
static void run_line(void) { (void)CamTest_LineCommand(line_cmd); }
static const char *capture_line(const char *l)
{
  line_cmd = l;
  return capture(run_line);
}

static void camera_ok(void)
{
  uint8_t *r = fake_i2c_add_device(OV7670_I2C_ADDR);

  r[OV7670_REG_PID] = OV7670_PID_VALUE;
  r[OV7670_REG_VER] = OV7670_VER_VALUE;
}

/* K04 (С1): пошук VSYNC — до вікна. Якщо кадр не почався, вікно не відкривається взагалі: ні
 * прапорець, ні підняття пріоритету, ні лічильник windows */
static void test_vsync_timeout_never_opens_the_window(void)
{
  camera_ok();
  fake_camera.status = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  fake_camera.on_capture = on_capture;
  active_in_capture = 0U;

  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT(1U, fake_camera.calls);
  TEST_ASSERT_EQUAL_UINT(0U, active_in_capture);               /* під час пошуку VSYNC прапорця немає */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_begins);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_ends);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_gaps);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_STORAGE] +
                             fake_app_os.wakes[APP_TASK_ENV]);   /* закривати нічого — нічого й будити */
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_Stats()->windows);
  TEST_ASSERT_FALSE(App_CaptureActive());

  /* а проходи відкладених задач у цей час виконуються як звичайно */
  fake_platform.uart_rx = "PING 3\r";
  fake_camera.on_capture = NULL;
  fake_camera.status = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_Stats()->deferred[CAPG_CMD]);
}

static void test_line_gap_hook_runs_after_each_read_line_inside_the_window(void)
{
  camera_ok();
  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT(CAMERA_HEIGHT, fake_app_os.capture_gaps);   /* 120 проміжків між лініями */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_gaps_outside);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_begins);

  fake_app_os_reset();
  (void)capture_line("CAM SKIP 1");
  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT((CAMERA_HEIGHT + 1U) / 2U, fake_app_os.capture_gaps);   /* skip: лише читані лінії */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_gaps_outside);
  (void)capture_line("CAM SKIP 0");
}

static void test_line_gap_outside_window_does_nothing(void)
{
  CaptureGate_LineGap(5000U);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_gaps);
  CaptureGate_Begin();
  CaptureGate_LineGap(5000U);
  CaptureGate_End();
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.capture_gaps);
}

/* K04 (short_frame): час до наступної лінії від Platform доходить до ОС без змін, а пізні лінії
 * кадру лічаться в DIAG name=capgate late_lines */
static void test_line_gap_passes_time_to_next_line_and_counts_late_lines(void)
{
  camera_ok();
  fake_camera.next_line_us = 6650U;
  fake_camera.late_lines = 3U;
  (void)capture(run_capture);
  TEST_ASSERT_EQUAL_UINT32(6650U, fake_app_os.last_gap_us);
  TEST_ASSERT_EQUAL_UINT32(3U, CaptureGate_Stats()->late_lines);
}

static void test_end_wakes_env_so_the_grid_tick_inside_the_window_is_not_lost(void)
{
  CaptureGate_Begin();
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_ENV]);
  CaptureGate_End();
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.wakes[APP_TASK_ENV]);

  /* серія зйомок підряд: кожне вікно будить env, а прохід після нього виконується (не «борг») */
  camera_ok();
  fake_platform.now_ms = TBD_PERIOD_ENV_US / 1000U;
  fake_platform_dht_values(40U, 21U);
  for (unsigned k = 0U; k < 5U; k++)
  {
    (void)capture(run_capture);
  }
  TEST_ASSERT_EQUAL_UINT(1U + 5U, fake_app_os.wakes[APP_TASK_ENV]);
  (void)AppTasks_EnvPass();                                    /* пробуджена env працює одразу після вікна */
  TEST_ASSERT_EQUAL_UINT32(1U, fake_platform.dht_calls);
}

/* K04 (Питання 4): CamTest_Capture лише під CamTest_BusyEnter — порушення лічиться */
static void test_capture_without_busy_enter_is_counted_as_unguarded(void)
{
  camera_ok();
  TEST_ASSERT_EQUAL_UINT32(0U, CamTest_UnguardedCaptures());
  TEST_ASSERT_TRUE(CamTest_BusyEnter());
  (void)capture(run_capture);
  CamTest_BusyExit();
  TEST_ASSERT_EQUAL_UINT32(0U, CamTest_UnguardedCaptures());   /* під захистом — 0 */
  (void)capture(run_capture);                                  /* без BusyEnter */
  TEST_ASSERT_EQUAL_UINT32(1U, CamTest_UnguardedCaptures());
}

static void test_capture_without_camera_never_opens_window(void)
{
  (void)capture(run_capture);                                  /* SCCB мовчить: кадру немає */
  TEST_ASSERT_EQUAL_UINT(0U, fake_camera.calls);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.capture_begins);
  TEST_ASSERT_FALSE(App_CaptureActive());
}

/* ---- тіки, втрачені під час зйомки (CaptureGate_LostTicks) ----------------------------------- */

#define HZ96   96000000U

static void test_lost_ticks_none_when_ticks_kept_up(void)
{
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 96000000U, HZ96, 1000U, 5000U, 6000U));
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(123U, 123U, HZ96, 1000U, 7U, 7U));
}

static void test_lost_ticks_catches_up_the_masked_frame(void)
{
  /* кадр 1,04 с за DWT, а тіків порахували 955 (≈ 85 втрачено: аналіз K04, A2) */
  TEST_ASSERT_EQUAL_UINT32(85U, CaptureGate_LostTicks(1000U, 1000U + 99840000U, HZ96, 1000U, 40U, 40U + 955U));
  /* ті самі виміри для частоти тіка 100 Гц: 104 за DWT − 95 порахованих */
  TEST_ASSERT_EQUAL_UINT32(9U, CaptureGate_LostTicks(0U, 99840000U, HZ96, 100U, 0U, 95U));
}

static void test_lost_ticks_never_takes_ticks_away(void)
{
  /* порахували на 1 більше, ніж минуло (фаза тіка): не відбираємо */
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 96000000U, HZ96, 1000U, 0U, 1001U));
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 96000000U, HZ96, 1000U, 0U, 5000U));
}

static void test_lost_ticks_rounds_to_nearest_without_bias(void)
{
  TEST_ASSERT_EQUAL_UINT32(1000U, CaptureGate_LostTicks(0U, 96000000U + 38399U, HZ96, 1000U, 0U, 0U));   /* 1000,399 */
  TEST_ASSERT_EQUAL_UINT32(1000U, CaptureGate_LostTicks(0U, 96000000U + 47999U, HZ96, 1000U, 0U, 0U));   /* 1000,4999 */
  TEST_ASSERT_EQUAL_UINT32(1001U, CaptureGate_LostTicks(0U, 96000000U + 48000U, HZ96, 1000U, 0U, 0U));   /* 1000,5 */
}

static void test_lost_ticks_survives_dwt_and_tick_wraparound(void)
{
  /* DWT перейшов через 2^32 посеред вікна 1,04 с; лічильник тіків теж */
  uint32_t c0 = 0xFFFFFFFFU - 40000000U;
  uint32_t c1 = c0 + 99840000U;
  uint32_t k0 = 0xFFFFFFF0U;

  TEST_ASSERT_TRUE(c1 < c0);
  TEST_ASSERT_TRUE((uint32_t)(k0 + 955U) < k0);
  TEST_ASSERT_EQUAL_UINT32(85U, CaptureGate_LostTicks(c0, c1, HZ96, 1000U, k0, k0 + 955U));
}

static void test_lost_ticks_zero_for_zero_clock(void)
{
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 96000000U, 0U, 1000U, 0U, 0U));
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 96000000U, HZ96, 0U, 0U, 0U));
}

/* Модель кадру: 120 ліній із кроком 8360 мкс, маска на 1707 мкс від початку кожної (PRIMASK),
 * межі тіка щоміліметра від довільної фази. Межа в масці лишає один відкладений запит на вікно,
 * решта втрачена. Після догону похибка часу не більша за 1 тік і не залежить від фази (перебір
 * фаз по 10 мкс); у середньому втрачається ≈ 85 тіків на кадр. */
#define MODEL_LINES    120U
#define MODEL_STEP_US  8360U
#define MODEL_WIN_US   1707U
#define MODEL_TICK_US  1000U
#define MODEL_SPAN_US  (MODEL_LINES * MODEL_STEP_US + 40000U)   /* лінії + хвіст кадру */

static bool model_in_window(uint32_t t)
{
  uint32_t k = t / MODEL_STEP_US;

  return (k < MODEL_LINES) && ((t - (k * MODEL_STEP_US)) < MODEL_WIN_US);
}

/* Скільки тіків дійшло до лічильника при межі першого тіка через phase мкс */
static uint32_t model_delivered(uint32_t phase)
{
  uint32_t delivered = 0U;

  for (uint32_t t = phase; t < MODEL_SPAN_US; t += MODEL_TICK_US)
  {
    if (!model_in_window(t))
    {
      delivered++;
    }
  }
  for (uint32_t k = 0U; k < MODEL_LINES; k++)
  {
    uint32_t w0 = k * MODEL_STEP_US;
    uint32_t first = (w0 > phase) ? (phase + (((w0 - phase) + MODEL_TICK_US - 1U) / MODEL_TICK_US) * MODEL_TICK_US)
                                  : phase;

    if (first < (w0 + MODEL_WIN_US))
    {
      delivered++;   /* хоч одна межа у вікні — один відкладений тік на розмаскуванні */
    }
  }
  return delivered;
}

static void test_model_catch_up_leaves_at_most_one_tick_error_for_every_phase(void)
{
  uint32_t cyc1 = MODEL_SPAN_US * (HZ96 / 1000000U);
  uint32_t true_ticks = MODEL_SPAN_US / MODEL_TICK_US;
  uint32_t lost_sum = 0U;
  uint32_t phases = 0U;

  for (uint32_t phase = 0U; phase < MODEL_TICK_US; phase += 10U)
  {
    uint32_t delivered = model_delivered(phase);
    uint32_t lost = CaptureGate_LostTicks(0U, cyc1, HZ96, 1000U, 0U, delivered);
    int32_t  err = (int32_t)(delivered + lost) - (int32_t)true_ticks;

    TEST_ASSERT_TRUE_MESSAGE(delivered + 60U < true_ticks, "модель мусить втрачати тіки без догону");
    TEST_ASSERT_TRUE_MESSAGE((err >= -1) && (err <= 1), "після догону лишається не більш як 1 тік");
    lost_sum += lost;
    phases++;
  }
  TEST_ASSERT_TRUE_MESSAGE(((lost_sum / phases) >= 70U) && ((lost_sum / phases) <= 100U), "≈ 85 тіків на кадр");
}


/* K04 (С4): догін після КОЖНОЇ лінії (App_CaptureLineGap). Модель та сама, але тіки лічаться до
 * моменту t — кінця маски лінії k (відкладений тік уже доставлено при розмаскуванні), а після кожної
 * лінії догоняється різниця (лічильник уже містить раніше догнане). Тоді відставання годинника в
 * будь-який момент вікна ≤ 1 тік (≈ 1 мс), а не ≈ 85 мс, як без догону до кінця вікна. */
static uint32_t model_delivered_until(uint32_t phase, uint32_t t_end)
{
  uint32_t delivered = 0U;

  for (uint32_t t = phase; t <= t_end; t += MODEL_TICK_US)
  {
    if (!model_in_window(t))
    {
      delivered++;
    }
  }
  for (uint32_t k = 0U; k < MODEL_LINES; k++)
  {
    uint32_t w0 = k * MODEL_STEP_US;
    uint32_t first = (w0 > phase) ? (phase + (((w0 - phase) + MODEL_TICK_US - 1U) / MODEL_TICK_US) * MODEL_TICK_US)
                                  : phase;

    if (((w0 + MODEL_WIN_US) <= t_end) && (first < (w0 + MODEL_WIN_US)))
    {
      delivered++;
    }
  }
  return delivered;
}

static void test_model_per_line_catch_up_keeps_clock_within_one_tick_all_through_the_window(void)
{
  uint32_t worst_with = 0U;
  uint32_t worst_without = 0U;

  for (uint32_t phase = 0U; phase < MODEL_TICK_US; phase += 10U)
  {
    uint32_t caught = 0U;

    for (uint32_t k = 0U; k < MODEL_LINES; k++)
    {
      uint32_t t = (k * MODEL_STEP_US) + MODEL_WIN_US;                  /* кінець маски лінії k */
      uint32_t true_ticks = (t >= phase) ? (((t - phase) / MODEL_TICK_US) + 1U) : 0U;
      uint32_t delivered = model_delivered_until(phase, t);
      uint32_t counter = delivered + caught;
      uint32_t lost = CaptureGate_LostTicks(0U, t * (HZ96 / 1000000U), HZ96, 1000U, 0U, counter);
      int32_t  err_with = (int32_t)(counter + lost) - (int32_t)true_ticks;
      int32_t  err_without = (int32_t)delivered - (int32_t)true_ticks;   /* догін лише в End */

      caught += lost;
      if ((uint32_t)(err_with < 0 ? -err_with : err_with) > worst_with)
      {
        worst_with = (uint32_t)(err_with < 0 ? -err_with : err_with);
      }
      if ((uint32_t)(err_without < 0 ? -err_without : err_without) > worst_without)
      {
        worst_without = (uint32_t)(err_without < 0 ? -err_without : err_without);
      }
    }
  }
  TEST_ASSERT_TRUE_MESSAGE(worst_with <= 1U, "після догону по лініях — не більш як 1 тік (< 2 мс)");
  TEST_ASSERT_TRUE_MESSAGE(worst_without >= 60U, "без нього відставання в кінці вікна ≈ 85 тіків");
}

static void test_per_line_catch_up_is_idempotent_when_nothing_is_lost(void)
{
  /* лічильник уже догнано до DWT: повторний виклик у наступному проміжку нічого не додає */
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 8360U * 96U, HZ96, 1000U, 0U, 8U));
  TEST_ASSERT_EQUAL_UINT32(0U, CaptureGate_LostTicks(0U, 8360U * 96U, HZ96, 1000U, 0U, 9U));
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
  RUN_TEST(test_vsync_timeout_never_opens_the_window);
  RUN_TEST(test_line_gap_hook_runs_after_each_read_line_inside_the_window);
  RUN_TEST(test_line_gap_outside_window_does_nothing);
  RUN_TEST(test_line_gap_passes_time_to_next_line_and_counts_late_lines);
  RUN_TEST(test_end_wakes_env_so_the_grid_tick_inside_the_window_is_not_lost);
  RUN_TEST(test_capture_without_busy_enter_is_counted_as_unguarded);
  RUN_TEST(test_capture_without_camera_never_opens_window);
  RUN_TEST(test_lost_ticks_none_when_ticks_kept_up);
  RUN_TEST(test_lost_ticks_catches_up_the_masked_frame);
  RUN_TEST(test_lost_ticks_never_takes_ticks_away);
  RUN_TEST(test_lost_ticks_rounds_to_nearest_without_bias);
  RUN_TEST(test_lost_ticks_survives_dwt_and_tick_wraparound);
  RUN_TEST(test_lost_ticks_zero_for_zero_clock);
  RUN_TEST(test_model_catch_up_leaves_at_most_one_tick_error_for_every_phase);
  RUN_TEST(test_model_per_line_catch_up_keeps_clock_within_one_tick_all_through_the_window);
  RUN_TEST(test_per_line_catch_up_is_idempotent_when_nothing_is_lost);
  return UNITY_END();
}
