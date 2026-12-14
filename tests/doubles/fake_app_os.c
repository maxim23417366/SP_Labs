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

bool App_JournalOwnerLog(uint8_t type, uint32_t arg, uint32_t ref, uint32_t *id)
{
  if (!fake_app_os.journal_owner)
  {
    return false;
  }
  if (fake_app_os.depth != 0)
  {
    fake_app_os.journal_in_critical++;
  }
  fake_app_os.journal_logs++;
  fake_app_os.journal_type = type;
  fake_app_os.journal_arg = arg;
  fake_app_os.journal_ref = ref;
  if (fake_app_os.journal_hook != NULL)
  {
    fake_app_os.journal_hook();
  }
  *id = fake_app_os.journal_full ? 0U : ++fake_app_os.journal_last_id;
  return true;
}

bool App_JournalOwnerCmd(app_journal_cmd_t cmd)
{
  if (fake_app_os.journal_owner)
  {
    fake_app_os.journal_cmds[cmd]++;
  }
  return fake_app_os.journal_owner;
}

bool App_JournalOwnerStats(app_journal_stats_t *out)
{
  if (fake_app_os.journal_owner)
  {
    *out = (app_journal_stats_t){ 1U, 2U, 3U, 4U, 5U, 6U };
  }
  return fake_app_os.journal_owner;
}
