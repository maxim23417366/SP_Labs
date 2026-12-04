/**
  ******************************************************************************
  * @file    app_wait.c
  * @brief   ЛР4 (K03, правки за рев'ю C6, D7): рішення «коли прокинути задачу ОС» — у App/,
  *          щоб їх перевіряли хостові тести, а Core/Src/app_rtos.c лише виконував.
  *
  *          Окремий файл від app_tasks.c, бо залежить від модулів sl_* (FSM, кнопки, журнал,
  *          camera link) напряму, а app_tasks.c бачить їх лише через слабкі хуки
  *          smartlock_hooks.h: збірка test_hooks_weak лінкується без sl_*. Оголошення —
  *          в app_tasks.h поруч з іншими AppTasks_*.
  ******************************************************************************
  */
#include "app_tasks.h"

#include "app_config.h"
#include "capture_gate.h"
#include "sl_buttons.h"
#include "sl_camera_link.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "smartlock_hooks.h"

uint32_t AppTasks_FsmWaitMs(uint32_t now_ms)
{
    uint32_t wait = TBD_FSM_POLL_MS;
    uint32_t due;

    /* EXIT_DELAY: залишок відліку. 0 в EXIT_DELAY без delay_done означає «щойно сплив, а
     * прохід ще не фіксував» — тоді не спати довго, а за 1 мс перевірити (таймер у цей момент
     * міг бути вже знятий за залишком 0). */
    due = SmartLock_FsmExitDelayRemainingMs(now_ms);
    if ((due == 0U) && (SmartLock_FsmState() == SL_STATE_EXIT_DELAY) && !SmartLock_FsmWaitingDoor())
    {
        due = 1U;
    }
    if ((due != 0U) && (due < wait))
    {
        wait = due;
    }
    /* тайм-аути результату камери і повтор запису PHOTO / PHOTO_ERR (sl_camera_link) */
    due = SmartLock_CameraLinkNextDueMs(now_ms);
    if ((due != 0U) && (due < wait))
    {
        wait = due;
    }
    return wait;
}

uint32_t AppTasks_CameraWaitMs(void)
{
    return SmartLock_CameraPending() ? TBD_CAMERA_RETRY_MS : TBD_CAMERA_IDLE_MS;
}

uint32_t AppTasks_ExitDelayRemainingMs(uint32_t now_ms)
{
    return SmartLock_FsmExitDelayRemainingMs(now_ms);
}

uint32_t AppTasks_ButtonsNextDueMs(uint32_t now_ms)
{
    return SmartLock_ButtonsNextDueMs(now_ms);
}

bool AppTasks_StoragePending(void)
{
    /* K04: поки відкрите вікно зйомки, прохід storage нічого не робить, тож «є що робити» було б
     * хибним, і задача крутилась би на пріоритеті вище за camera без сну */
    return (SmartLock_JournalPending() != 0U) && !App_CaptureActive();
}
