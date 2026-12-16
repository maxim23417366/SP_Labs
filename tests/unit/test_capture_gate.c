/**
  * @file    test_capture_gate.c
  * @brief   ЛР4 (K04): вікно зйомки кадру (capture_gate.c): прапорець вікна, лічильники відкладеного,
  *          хуки ОС (App_CaptureBegin / End) — раз на вікно, парно, і розрахунок тіків, втрачених
  *          під маскою переривань (CaptureGate_LostTicks).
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
  SmartLock_JournalInit();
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
