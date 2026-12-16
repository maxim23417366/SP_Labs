/**
  ******************************************************************************
  * @file    app_wait.c
  * @brief   Найближчий дедлайн кнопок для AO Buttons (BTN_TIMEOUT).
  *
  *          Окремий файл від app_tasks.c, бо залежить від sl_buttons напряму, а app_tasks.c
  *          бачить модулі sl_* лише через слабкі хуки smartlock_hooks.h: збірка test_hooks_weak
  *          лінкується без sl_*. ЛР5 (K06): рішення «коли прокинути задачу ОС» для fsm, camera і
  *          storage прибрано разом із задачами.
  ******************************************************************************
  */
#include "app_tasks.h"

#include "sl_buttons.h"

uint32_t AppTasks_ButtonsNextDueMs(uint32_t now_ms)
{
    return SmartLock_ButtonsNextDueMs(now_ms);
}
