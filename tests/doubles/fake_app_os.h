/**
  * @file    fake_app_os.h
  * @brief   ЛР4 (K03): сильна заміна шва App ↔ ОС (App/app_os.h) для хостових тестів.
  *
  *          Лінкується лише в тести, яким треба бачити виклики (test_os_seam);
  *          решта тестів бере слабкі порожні реалізації з app_os_weak.c.
  *          Рахує вхід / вихід критичних секцій (поточна й найбільша глибина,
  *          «зайві» виходи) і пробудження за задачами.
  */
#ifndef FAKE_APP_OS_H
#define FAKE_APP_OS_H

#include "app_os.h"

typedef struct
{
  unsigned enters;
  unsigned exits;
  int      depth;                       /* поточна вкладеність */
  int      max_depth;
  unsigned underflows;                  /* Exit без Enter */
  unsigned wakes[APP_TASK_COUNT];
  unsigned wakes_bad;                   /* задача поза enum */
  unsigned log_locks;                   /* App_LogLock() */
  unsigned log_unlocks;
  int      log_depth;                   /* поточна вкладеність (мусить бути 0 або 1: блокування не рекурсивне) */
  int      log_max_depth;
  unsigned log_underflows;              /* Unlock без Lock */
  unsigned wake_args[APP_TASK_COUNT];   /* K04: App_OsWakeArg() (входить і в wakes[]) */
  uint32_t last_arg[APP_TASK_COUNT];    /* останнє число, з яким будили задачу */
  unsigned capture_begins;              /* K04: App_CaptureBegin() */
  unsigned capture_ends;
  int      capture_depth;               /* має бути 0 або 1: вікно зйомки не вкладається */
  int      capture_max_depth;
  unsigned capture_underflows;          /* End без Begin */
  unsigned capture_gaps;                /* K04: App_CaptureLineGap() — проміжок після прочитаної лінії */
  unsigned capture_gaps_outside;        /* … викликаний поза вікном (мусить бути 0) */
  uint32_t last_gap_us;                 /* next_line_us останнього проміжку */
  bool     journal_owner;               /* ЛР5 (H03): true — журналом «володіє AO Storage» */
  bool     journal_full;                /* власник відповідає SL_LOG_ID_NONE */
  unsigned journal_logs;
  uint8_t  journal_type;
  uint32_t journal_arg;
  uint32_t journal_ref;
  uint32_t journal_last_id;
  unsigned journal_in_critical;         /* запис із критичної секції: у прошивці це зупинка (мусить бути 0) */
  unsigned journal_cmds[4];             /* за app_journal_cmd_t */
  void   (*journal_hook)(void);         /* виконується «поки задача чекає LOG_ID» */
} fake_app_os_t;

extern fake_app_os_t fake_app_os;

void fake_app_os_reset(void);

#endif /* FAKE_APP_OS_H */
