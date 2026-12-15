/**
  ******************************************************************************
  * @file    app_os_weak.c
  * @brief   Слабкі реалізації шва App ↔ ОС (app_os.h): без ОС нічого не роблять.
  *
  *          Хостові тести і Super Loop ЛР3 виконуються в одному потоці — захищати
  *          нічого, будити нікого. Прошивка ЛР4 підміняє їх у Core/Src/app_rtos.c.
  ******************************************************************************
  */
#include "app_os.h"

__attribute__((weak)) void App_CriticalEnter(void)
{
}

__attribute__((weak)) void App_CriticalExit(void)
{
}

__attribute__((weak)) void App_LogLock(void)
{
}

__attribute__((weak)) void App_LogUnlock(void)
{
}

__attribute__((weak)) void App_OsWake(app_os_task_t t)
{
    (void)t;
}

__attribute__((weak)) void App_OsWakeArg(app_os_task_t t, uint32_t arg)
{
    (void)t;
    (void)arg;
}

__attribute__((weak)) void App_CaptureBegin(void)
{
}

__attribute__((weak)) void App_CaptureEnd(void)
{
}

__attribute__((weak)) void App_CaptureLineDone(void)
{
}

__attribute__((weak)) void App_CaptureLineGap(uint32_t next_line_us)
{
    (void)next_line_us;
}

__attribute__((weak)) const char *App_LoopName(void)
{
    return "superloop";
}

__attribute__((weak)) void App_OsPrintMem(void)
{
}

__attribute__((weak)) bool App_OsTasksCommand(const char *line)
{
    (void)line;
    return false;
}

__attribute__((weak)) bool App_OsQstatCommand(const char *line)
{
    (void)line;
    return false;
}

__attribute__((weak)) bool App_OsCostCommand(const char *line)
{
    (void)line;
    return false;
}

__attribute__((weak)) bool App_JournalOwnerLog(uint8_t type, uint32_t arg, uint32_t ref, uint32_t *id)
{
    (void)type;
    (void)arg;
    (void)ref;
    (void)id;
    return false;
}

__attribute__((weak)) bool App_JournalOwnerCmd(app_journal_cmd_t cmd)
{
    (void)cmd;
    return false;
}

__attribute__((weak)) bool App_JournalOwnerStats(app_journal_stats_t *out)
{
    (void)out;
    return false;
}
