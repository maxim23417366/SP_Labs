/**
  * @file    test_app_os.c
  * @brief   ЛР4 (K03): слабкі реалізації шва App ↔ ОС (App/app_os_weak.c). Без
  *          fake_app_os: так працюють Super Loop ЛР3 і всі решта хостових тестів.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_os.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_platform.h"

void setUp(void)
{
  fake_platform_reset();
}

void tearDown(void)
{
}

static void test_weak_critical_and_wake_are_harmless(void)
{
  App_CriticalEnter();
  App_CriticalEnter();   /* вкладені */
  App_CriticalExit();
  App_CriticalExit();
  for (int t = 0; t < (int)APP_TASK_COUNT; t++)
  {
    App_OsWake((app_os_task_t)t);
  }
  App_OsWake((app_os_task_t)APP_TASK_COUNT);   /* поза переліком — теж без наслідків */
  TEST_PASS();
}

static void test_weak_loop_name_is_superloop(void)
{
  TEST_ASSERT_EQUAL_STRING("superloop", App_LoopName());
}

static void test_modules_work_with_weak_seam(void)
{
  sl_event_t ev;

  Evt_Init();
  SmartLock_EventsInit();
  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_MOTION, 7U));
  TEST_ASSERT_TRUE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_EQUAL(SL_EV_MOTION, ev.type);
  TEST_ASSERT_EQUAL_UINT(1U, Evt_Pending());   /* fsm_motion від TakeEvent */
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_weak_critical_and_wake_are_harmless);
  RUN_TEST(test_weak_loop_name_is_superloop);
  RUN_TEST(test_modules_work_with_weak_seam);
  return UNITY_END();
}
