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
} fake_app_os_t;

extern fake_app_os_t fake_app_os;

void fake_app_os_reset(void);

#endif /* FAKE_APP_OS_H */
