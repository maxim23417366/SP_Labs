/**
  * @file    fake_app_os.c
  * @brief   Рахівник викликів шва App ↔ ОС (див. fake_app_os.h). Сильні символи
  *          підміняють слабкі з firmware/App/app_os_weak.c.
  */
#include "fake_app_os.h"

#include <string.h>

fake_app_os_t fake_app_os;

void fake_app_os_reset(void)
{
  (void)memset(&fake_app_os, 0, sizeof(fake_app_os));
}

void App_CriticalEnter(void)
{
  fake_app_os.enters++;
  fake_app_os.depth++;
  if (fake_app_os.depth > fake_app_os.max_depth)
  {
    fake_app_os.max_depth = fake_app_os.depth;
  }
}

void App_CriticalExit(void)
{
  fake_app_os.exits++;
  if (fake_app_os.depth == 0)
  {
    fake_app_os.underflows++;
    return;
  }
  fake_app_os.depth--;
}

void App_LogLock(void)
{
  fake_app_os.log_locks++;
  fake_app_os.log_depth++;
  if (fake_app_os.log_depth > fake_app_os.log_max_depth)
  {
    fake_app_os.log_max_depth = fake_app_os.log_depth;
  }
}

void App_LogUnlock(void)
{
  fake_app_os.log_unlocks++;
  if (fake_app_os.log_depth == 0)
  {
    fake_app_os.log_underflows++;
    return;
  }
  fake_app_os.log_depth--;
}

void App_OsWake(app_os_task_t t)
{
  if ((unsigned)t < (unsigned)APP_TASK_COUNT)
  {
    fake_app_os.wakes[t]++;
  }
  else
  {
    fake_app_os.wakes_bad++;
  }
}

void App_OsWakeArg(app_os_task_t t, uint32_t arg)
{
  App_OsWake(t);
  if ((unsigned)t < (unsigned)APP_TASK_COUNT)
  {
    fake_app_os.wake_args[t]++;
    fake_app_os.last_arg[t] = arg;
  }
}

void App_CaptureBegin(void)
{
  fake_app_os.capture_begins++;
  fake_app_os.capture_depth++;
  if (fake_app_os.capture_depth > fake_app_os.capture_max_depth)
  {
    fake_app_os.capture_max_depth = fake_app_os.capture_depth;
  }
}

void App_CaptureEnd(void)
{
  fake_app_os.capture_ends++;
  if (fake_app_os.capture_depth == 0)
  {
    fake_app_os.capture_underflows++;
    return;
  }
  fake_app_os.capture_depth--;
}

void App_CaptureLineGap(uint32_t next_line_us)
{
  fake_app_os.capture_gaps++;
  fake_app_os.last_gap_us = next_line_us;
  if (fake_app_os.capture_depth == 0)
  {
    fake_app_os.capture_gaps_outside++;
  }
}

const char *App_LoopName(void)
{
  return "freertos";
}
