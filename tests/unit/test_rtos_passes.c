/**
  * @file    test_rtos_passes.c
  * @brief   ЛР4 (K03, правки за рев'ю): проходи задач ОС (app_tasks.c) роблять усе, що
  *          робив один прохід Super Loop ЛР3, а рішення про час задач ОС (період без
  *          «боргу», очікування fsm, нагляд за MPU) — у App/ і перевіряються тут, без ядра.
  *
  *          Час — fake_platform: Platform_Millis() = now_ms, Platform_Cycles() =
  *          now_ms · 1000 (1 такт = 1 мкс).
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_sensors.h"
#include "perf.h"
#include "platform.h"
#include "sched.h"
#include "sl_buttons.h"
#include "sl_camera_link.h"
#include "sl_env.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "sl_security.h"
#include "smartlock_hooks.h"

/* ---- перехоплення stdout ------------------------------------------------------- */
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
  fake_i2c_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status  = DEV_ERR_NACK;
  app_devices.baro_status = DEV_ERR_NACK;
  Perf_Init();
  Sched_Init();
  App_SensorServiceReset();
  SmartLock_JournalInit();
  SmartLock_FsmInit();
  SmartLock_ButtonsInit();
  SmartLock_SecurityInit();
  SmartLock_EnvInit();
  AppTasks_Init();
}

void tearDown(void)
{
}

static void power_cycle_mpu(void)
{
  uint8_t *r = fake_i2c_device_regs(MPU6050_I2C_ADDR);

  r[MPU6050_REG_PWR_MGMT_1] = 0x40U;
  memset(&r[MPU6050_REG_ACCEL_XOUT_H], 0, MPU6050_SAMPLE_LEN);
}

static void env_pass_void(void)
{
  (void)AppTasks_EnvPass();
}

static const char *env_pass_text(void)
{
  return capture(env_pass_void);
}

/* ---- B1: App_Loop() = Platform_Poll + Sched_RunOnce + App_SensorService ------------- */

static void run_all_passes(void)
{
  (void)AppTasks_FsmPass();
  (void)AppTasks_ButtonsPass();
  (void)AppTasks_SecurityPass();
  (void)AppTasks_EnvPass();
  (void)AppTasks_CameraPass();
  (void)AppTasks_StoragePass();
  (void)AppTasks_CmdPass();
  (void)AppTasks_LoggerPass();
}

static void test_every_part_of_app_loop_is_reachable_from_task_passes(void)
{
  size_t   i2c_loop;
  size_t   i2c_pass;
  unsigned polls_loop;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());

  /* Еталон: що робить один App_Loop() */
  fake_platform.now_ms = TBD_PERIOD_ENV_US / 1000U;
  fake_platform.poll_calls = 0U;
  i2c_loop = fake_i2c_log_count();
  App_Loop();
  i2c_loop = fake_i2c_log_count() - i2c_loop;
  polls_loop = fake_platform.poll_calls;
  TEST_ASSERT_EQUAL_UINT(1U, polls_loop);        /* Platform_Poll() */
  TEST_ASSERT_TRUE(i2c_loop > 0U);               /* App_SensorService(): mpu6050_check() */

  /* Те саме з проходів задач, без App_Loop() */
  setUp();
  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  fake_platform.now_ms = TBD_PERIOD_ENV_US / 1000U;
  fake_platform.poll_calls = 0U;
  i2c_pass = fake_i2c_log_count();
  run_all_passes();
  i2c_pass = fake_i2c_log_count() - i2c_pass;

  TEST_ASSERT_EQUAL_UINT(polls_loop, fake_platform.poll_calls);   /* cmd: Platform_Poll() */
  TEST_ASSERT_TRUE(i2c_pass >= i2c_loop);                         /* env: App_SensorService() */
  for (int i = 0; i < Sched_Count(); i++)                         /* Sched_RunOnce(): усі задачі */
  {
    TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(i)->polls);
  }
}

static void test_env_wake_keeps_mpu_supervision_period_of_lr3(void)
{
  size_t n0;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  n0 = fake_i2c_log_count();

  /* прокидання env що TBD_ENV_WAKE_MS: нагляд раз на TBD_MPU_RETRY_MS, DHT11 + BMP180 — раз на 2 с */
  for (uint32_t t = TBD_ENV_WAKE_MS; t <= 4U * TBD_ENV_WAKE_MS; t += TBD_ENV_WAKE_MS)
  {
    fake_platform.now_ms = t;
    (void)AppTasks_EnvPass();
    TEST_ASSERT_EQUAL_size_t(n0 + (t / TBD_MPU_RETRY_MS), fake_i2c_log_count());
    TEST_ASSERT_EQUAL_UINT32(t / (TBD_PERIOD_ENV_US / 1000U), Sched_Task(3)->polls);
  }
}

static void test_env_pass_tolerates_one_ms_skew_without_debt(void)
{
  /* тік ОС відстає від TIM11 на 1 мс: прохід о 1999 мс — ще «свій» */
  fake_platform.now_ms = 1999U;
  (void)AppTasks_EnvPass();
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(3)->polls);
  fake_platform.now_ms = 2999U;
  (void)AppTasks_EnvPass();
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(3)->polls);
  fake_platform.now_ms = 3999U;
  (void)AppTasks_EnvPass();
  TEST_ASSERT_EQUAL_UINT32(2U, Sched_Task(3)->polls);   /* період 2 с, а не 2 с − 1 мс щоразу */

  /* довга пауза (ядро не давало процесора): один прохід, а не серія «боргу» */
  fake_platform.now_ms = 60000U;
  (void)AppTasks_EnvPass();
  TEST_ASSERT_EQUAL_UINT32(3U, Sched_Task(3)->polls);
  fake_platform.now_ms = 61000U;
  (void)AppTasks_EnvPass();
  TEST_ASSERT_EQUAL_UINT32(3U, Sched_Task(3)->polls);
}

static void test_mpu_fault_and_recover_reported_from_env_wakes(void)
{
  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  fake_platform.now_ms = 0U;
  TEST_ASSERT_EQUAL_STRING("", env_pass_text());

  power_cycle_mpu();   /* GY-521 вийняли і вставили під напругою */
  fake_platform.now_ms = TBD_ENV_WAKE_MS;
  TEST_ASSERT_EQUAL_STRING("MPU,FAULT,err=state,note=sensor_reset\r\n", env_pass_text());
  fake_platform.now_ms = 2U * TBD_ENV_WAKE_MS;   /* відновлення — на наступному прокиданні, як у ЛР3 */
  TEST_ASSERT_EQUAL_STRING_LEN("MPU,RECOVER,ok,n=1\r\n", env_pass_text(), 20);   /* далі — рядок ENV: DHT11 теж на черзі */
  TEST_ASSERT_EQUAL(DEV_OK, app_devices.mpu_status);
}

/* ---- B2: 64-бітний час переживає тишу між проходами ----------------------------------- */

static void test_time64_is_kept_by_every_task_pass_while_idle(void)
{
  bool (*const pass[])(void) = { AppTasks_FsmPass, AppTasks_ButtonsPass, AppTasks_SecurityPass,
                                 AppTasks_EnvPass, AppTasks_CameraPass, AppTasks_StoragePass,
                                 AppTasks_CmdPass, AppTasks_LoggerPass };
  uint64_t expect = 0U;

  /* Один тік лічильника = 1 мкс. 2 200 000 мс = 2,2·10^9 мкс: менше за оберт 2^32, але
   * два таких проміжки вже більші. Подій немає, лише проходи: кожен з 8 мусить «підхопити»
   * час, інакше цілий оберт 2^32 мкс загубиться. */
  for (unsigned i = 0U; i < 8U; i++)
  {
    fake_platform.now_ms += 2200000U;
    expect += 2200000ULL * 1000ULL;
    (void)pass[i]();
  }
  fake_platform.now_ms += 1000U;
  expect += 1000ULL * 1000ULL;
  TEST_ASSERT_EQUAL_UINT64(expect, Perf_TimeUs64());
  TEST_ASSERT_TRUE(expect > (1ULL << 33));
}

static void test_logger_pass_alone_keeps_time64(void)
{
  uint64_t expect = 0U;

  /* лише logger (цикл прокидається щонайбільше через TBD_LOGGER_PERIOD_MS): 3 проміжки
   * по 2,2·10^9 мкс — разом понад 2^33 */
  for (unsigned i = 0U; i < 3U; i++)
  {
    fake_platform.now_ms += 2200000U;
    expect += 2200000ULL * 1000ULL;
    (void)AppTasks_LoggerPass();
  }
  TEST_ASSERT_EQUAL_UINT64(expect, Perf_TimeUs64());
}

/* ---- C6: арифметика періоду задач ОС (AppPeriod_*), обгортання тіків і зсув ±1 --------- */

static void test_period_wait_and_due_across_tick_wraparound(void)
{
  app_period_t p;

  AppPeriod_Init(&p, 0xFFFFFFF0U, 20U);          /* next = 0x00000004 — через обгортання */
  TEST_ASSERT_EQUAL_UINT32(0x00000004U, p.next);
  TEST_ASSERT_EQUAL_UINT32(20U, AppPeriod_Wait(&p, 0xFFFFFFF0U, 0U));
  TEST_ASSERT_EQUAL_UINT32(5U, AppPeriod_Wait(&p, 0xFFFFFFFFU, 0U));
  TEST_ASSERT_FALSE(AppPeriod_Due(&p, 0xFFFFFFFFU, 0U));
  TEST_ASSERT_FALSE(AppPeriod_Due(&p, 0x00000003U, 0U));
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 0x00000004U, 0U));
  TEST_ASSERT_EQUAL_UINT32(0x00000018U, p.next);   /* рівно +період, без накопичення затримки */
  TEST_ASSERT_EQUAL_UINT32(0U, AppPeriod_Wait(&p, 0x00000018U, 0U));
}

static void test_period_overrun_has_no_debt_and_wait_floor_is_one_tick(void)
{
  app_period_t p;

  AppPeriod_Init(&p, 1000U, 20U);                  /* next = 1020 */
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 1100U, 0U));  /* пропущено п'ять періодів */
  TEST_ASSERT_EQUAL_UINT32(1120U, p.next);         /* від now, а не серія запусків підряд */
  TEST_ASSERT_FALSE(AppPeriod_Due(&p, 1101U, 0U));

  /* D8: прохід, що сам зайняв ≥ період, — далі очікування не менше 1 тіка (floor) */
  TEST_ASSERT_EQUAL_UINT32(0U, AppPeriod_Wait(&p, 1120U, 0U));
  TEST_ASSERT_EQUAL_UINT32(1U, AppPeriod_Wait(&p, 1120U, 1U));
  TEST_ASSERT_EQUAL_UINT32(1U, AppPeriod_Wait(&p, 1500U, 1U));
  TEST_ASSERT_EQUAL_UINT32(19U, AppPeriod_Wait(&p, 1101U, 1U));   /* не прострочено — floor не діє */

  /* така сама поведінка біля обгортання */
  AppPeriod_Init(&p, 0xFFFFFFF0U, 20U);
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 0x00000040U, 0U));
  TEST_ASSERT_EQUAL_UINT32(0x00000054U, p.next);
}

static void test_period_tolerates_one_unit_skew_between_clocks(void)
{
  app_period_t p;

  AppPeriod_Init(&p, 0U, 2000U);
  TEST_ASSERT_FALSE(AppPeriod_Due(&p, 1999U, 0U));   /* без допуску: на 1 раніше — ще ні */
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 1999U, 1U));    /* допуск ±1 */
  TEST_ASSERT_EQUAL_UINT32(4000U, p.next);           /* вузол сітки не з'їхав на 1 */
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 4001U, 1U));    /* і на 1 пізніше */
  TEST_ASSERT_EQUAL_UINT32(6000U, p.next);

  AppPeriod_Init(&p, 0xFFFFFFFFU, 20U);              /* next = 19 */
  TEST_ASSERT_FALSE(AppPeriod_Due(&p, 17U, 1U));
  TEST_ASSERT_TRUE(AppPeriod_Due(&p, 18U, 1U));
}

/* ---- C6: AppTasks_FsmWaitMs — коли fsm мусить прокинутись без сповіщення ---------------- */

static void fsm_to_exit_delay_at(uint32_t t_ms)
{
  fake_platform.now_ms = t_ms;
  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW));
  (void)AppTasks_FsmPass();
  TEST_ASSERT_EQUAL(SL_STATE_EXIT_DELAY, SmartLock_FsmState());
}

static void test_fsm_wait_is_long_cap_when_nothing_is_pending(void)
{
  TEST_ASSERT_EQUAL_UINT32(TBD_FSM_POLL_MS, AppTasks_FsmWaitMs(0U));
  TEST_ASSERT_TRUE(TBD_FSM_POLL_MS >= 500U);       /* страхувальний запас, а не опитування кожні 100 мс */
}

static void test_fsm_wait_follows_exit_delay_remainder(void)
{
  fsm_to_exit_delay_at(1000U);
  TEST_ASSERT_EQUAL_UINT32(TBD_FSM_POLL_MS, AppTasks_FsmWaitMs(1000U));        /* ще далеко: запас */
  TEST_ASSERT_EQUAL_UINT32(300U, AppTasks_FsmWaitMs(1000U + SL_EXIT_DELAY_MS - 300U));
  TEST_ASSERT_EQUAL_UINT32(1U, AppTasks_FsmWaitMs(1000U + SL_EXIT_DELAY_MS - 1U));
  /* сплив, а прохід ще не зафіксував: не спати довго */
  TEST_ASSERT_EQUAL_UINT32(1U, AppTasks_FsmWaitMs(1000U + SL_EXIT_DELAY_MS));
  fake_platform.now_ms = 1000U + SL_EXIT_DELAY_MS;
  (void)AppTasks_FsmPass();                          /* delay_done, двері невідомі — чекаємо DOOR_CLOSED */
  TEST_ASSERT_TRUE(SmartLock_FsmWaitingDoor());
  TEST_ASSERT_EQUAL_UINT32(TBD_FSM_POLL_MS, AppTasks_FsmWaitMs(1000U + SL_EXIT_DELAY_MS));
  TEST_ASSERT_EQUAL_UINT32(0U, AppTasks_ExitDelayRemainingMs(1000U + SL_EXIT_DELAY_MS));
}

static void test_fsm_wait_exit_delay_across_millis_wraparound(void)
{
  fsm_to_exit_delay_at(0xFFFFFFF0U);                 /* відлік стартує за 16 мс до обгортання Platform_Millis() */
  TEST_ASSERT_EQUAL_UINT32(SL_EXIT_DELAY_MS, AppTasks_ExitDelayRemainingMs(0xFFFFFFF0U));
  TEST_ASSERT_EQUAL_UINT32(10U, AppTasks_FsmWaitMs(0xFFFFFFF0U + SL_EXIT_DELAY_MS - 10U));
  TEST_ASSERT_EQUAL_UINT32(10U, AppTasks_ExitDelayRemainingMs(0xFFFFFFF0U + SL_EXIT_DELAY_MS - 10U));
  TEST_ASSERT_EQUAL_UINT32(1U, AppTasks_FsmWaitMs(0xFFFFFFF0U + SL_EXIT_DELAY_MS));
}

static void test_fsm_wait_follows_camera_link_deadlines(void)
{
  uint32_t id = SmartLock_LogEvent(SL_LOG_MOTION, 0U);

  SmartLock_CameraStubSetAccept(true);
  fake_platform.now_ms = 5000U;
  TEST_ASSERT_TRUE(SmartLock_CameraLinkStart(id, 5000U));
  TEST_ASSERT_EQUAL_UINT32(TBD_FSM_POLL_MS, AppTasks_FsmWaitMs(5000U));
  TEST_ASSERT_EQUAL_UINT32(400U, AppTasks_FsmWaitMs(5000U + TBD_CAM_RESULT_TIMEOUT_MS - 400U));
  TEST_ASSERT_EQUAL_UINT32(1U, AppTasks_FsmWaitMs(5000U + TBD_CAM_RESULT_TIMEOUT_MS));   /* вже просрочено */
  TEST_ASSERT_EQUAL_UINT32(1U, AppTasks_FsmWaitMs(5000U + TBD_CAM_RESULT_TIMEOUT_MS + 777U));
  SmartLock_CameraStubReset();
}

static void test_fsm_wait_retries_photo_record_when_journal_is_full(void)
{
  uint32_t id = SmartLock_LogEvent(SL_LOG_MOTION, 0U);

  SmartLock_CameraStubSetAccept(true);
  TEST_ASSERT_TRUE(SmartLock_CameraLinkStart(id, 0U));
  while (SmartLock_LogEvent(SL_LOG_PHOTO, 0U) != SL_LOG_ID_NONE)   /* забити FIFO журналу до кінця */
  {
  }
  SmartLock_OnCameraResult(id, 7U, SL_CAM_OK);          /* результат є, а записати PHOTO нікуди */
  TEST_ASSERT_TRUE(SmartLock_CameraLinkPending() > 0U);
  TEST_ASSERT_EQUAL_UINT32(TBD_CAMLINK_RETRY_MS, AppTasks_FsmWaitMs(0U));
  SmartLock_CameraStubReset();
}

static void test_storage_and_buttons_wrappers_report_app_state(void)
{
  TEST_ASSERT_FALSE(AppTasks_StoragePending());
  (void)SmartLock_LogEvent(SL_LOG_MOTION, 0U);
  TEST_ASSERT_TRUE(AppTasks_StoragePending());
  TEST_ASSERT_EQUAL_UINT32(SmartLock_ButtonsNextDueMs(0U), AppTasks_ButtonsNextDueMs(0U));
}

/* ---- C3: security за фронтом EXTI не читає MPU і не рахує геркон ------------------------- */

static void test_exti_wake_does_not_read_mpu_or_debounce_door(void)
{
  size_t     n0;
  uint32_t   jit0;
  sl_event_t ev;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  fake_platform.inputs &= ~PLATFORM_IN_DOOR;
  fake_platform.now_ms = 20U;
  TEST_ASSERT_TRUE(AppTasks_SecurityPass());              /* крок сітки: читає MPU */
  TEST_ASSERT_TRUE(fake_i2c_log_count() > 0U);

  /* Шум на лінії MPU_INT / PIR між кроками сітки: кожен фронт будить задачу раніше. Кроки сітки
   * 20 мс — по одному читанню MPU і одному вузлу джитера, ранні проходи — жодного */
  n0   = fake_i2c_log_count();
  jit0 = Sched_Task(2)->jit_n;
  for (uint32_t k = 2U; k <= 11U; k++)
  {
    for (uint32_t d = 1U; d <= 9U; d += 2U)
    {
      fake_platform.now_ms = (20U * (k - 1U)) + d;
      fake_platform_raise_event(PLATFORM_EV_MPU_INT, fake_platform.now_ms * 1000U);
      (void)AppTasks_SecurityEdgePass();
    }
    TEST_ASSERT_EQUAL_size_t(n0 + (k - 2U), fake_i2c_log_count());   /* ще k − 2 кроків сітки пройшло */
    fake_platform.now_ms = 20U * k;
    (void)AppTasks_SecurityPass();
  }
  TEST_ASSERT_EQUAL_size_t(n0 + 10U, fake_i2c_log_count());          /* рівно по одному читанню на крок сітки */
  TEST_ASSERT_EQUAL_UINT32(jit0 + 10U, Sched_Task(2)->jit_n);        /* і по одному вузлу джитера */
  /* єдина подія — початковий стан геркона, підтверджений на сітці через 100 мс; ні TAMPER, ні MOTION */
  TEST_ASSERT_TRUE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_EQUAL(SL_EV_DOOR_CLOSED, ev.type);
  TEST_ASSERT_FALSE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_TRUE(Sched_Task(2)->exec.count > 11U);                 /* ранні проходи — у статистиці проходів */
}

static void test_exti_wake_turns_pir_edge_into_motion_without_i2c(void)
{
  size_t n0;

  TEST_ASSERT_EQUAL(DEV_OK, fake_sensors_mpu_attach());
  fake_platform.inputs &= ~PLATFORM_IN_DOOR;
  fake_platform.now_ms = 20U;
  (void)AppTasks_SecurityPass();                          /* база PIR */
  n0 = fake_i2c_log_count();

  fake_platform.now_ms = 25U;
  fake_platform.inputs |= PLATFORM_IN_PIR;
  fake_platform_raise_event(PLATFORM_EV_PIR, 25000U);
  TEST_ASSERT_TRUE(AppTasks_SecurityEdgePass());
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_EventsPending());  /* MOTION одразу, не чекаючи кроку сітки */
  TEST_ASSERT_EQUAL_size_t(n0, fake_i2c_log_count());

  fake_platform.now_ms = 40U;                             /* наступний крок сітки: MPU знову читається */
  (void)AppTasks_SecurityPass();
  TEST_ASSERT_TRUE(fake_i2c_log_count() > n0);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_EventsPending());  /* фронт + рівень — одна подія */
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_every_part_of_app_loop_is_reachable_from_task_passes);
  RUN_TEST(test_env_wake_keeps_mpu_supervision_period_of_lr3);
  RUN_TEST(test_env_pass_tolerates_one_ms_skew_without_debt);
  RUN_TEST(test_mpu_fault_and_recover_reported_from_env_wakes);
  RUN_TEST(test_time64_is_kept_by_every_task_pass_while_idle);
  RUN_TEST(test_logger_pass_alone_keeps_time64);
  RUN_TEST(test_period_wait_and_due_across_tick_wraparound);
  RUN_TEST(test_period_overrun_has_no_debt_and_wait_floor_is_one_tick);
  RUN_TEST(test_period_tolerates_one_unit_skew_between_clocks);
  RUN_TEST(test_fsm_wait_is_long_cap_when_nothing_is_pending);
  RUN_TEST(test_fsm_wait_follows_exit_delay_remainder);
  RUN_TEST(test_fsm_wait_exit_delay_across_millis_wraparound);
  RUN_TEST(test_fsm_wait_follows_camera_link_deadlines);
  RUN_TEST(test_fsm_wait_retries_photo_record_when_journal_is_full);
  RUN_TEST(test_storage_and_buttons_wrappers_report_app_state);
  RUN_TEST(test_exti_wake_does_not_read_mpu_or_debounce_door);
  RUN_TEST(test_exti_wake_turns_pir_edge_into_motion_without_i2c);
  return UNITY_END();
}
