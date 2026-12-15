/**
  ******************************************************************************
  * @file    sl_diag.c
  * @brief   ЛР3 (I10): лічильники діагностики модулів SmartLock у STATS.
  *
  *          Єдина прошивка: STATS (I03) показує не лише час задач, а й те, чи
  *          модулі K02–K08 / I09 нічого не губили (docs/lab_3/fsm-access-control.md,
  *          «додати при I10»). Сильна SmartLock_PrintDiag() (smartlock_hooks.h)
  *          замінює слабку зі smartlock_hooks_weak.c. Ім'я sl_* — щоб бінарник
  *          слабких реалізацій (tests/Makefile, test_hooks_weak) її не лінкував.
  *
  *          Формат — по рядку на модуль, «ключ=значення» (як EVQ / UART у STATS):
  *            DIAG name=fsm state=<стан> ignored=<n> cam_rejected=<n>
  *            DIAG name=buttons dropped=<n> late=<n> key_lost=<n> key_burst=<n> edges=<a>/<b>/<c>/<d> irq_lost=<n>
  *              (late — натискання коду, прийняті з відкладених серій фронтів, коли цикл
  *               стояв у довгій операції; key_lost — випадки, коли втрата фронтів могла
  *               змінити рішення: серію з переповненням закрито без читання рівня, або фронт
  *               з хибним номером кнопки; у нормі 0; key_burst — скільки разів кільце фронтів
  *               переповнилось і фронти пішли у «пачку» (не втрата, рішення за рівнем після
  *               тиші); edges — усі фронти кнопок 1–4 від старту, разом із пачками, показує
  *               шум на лінії без натискань; issue #51, #54; irq_lost — ЛР5 K04: пробудження з EXTI,
  *               що не дійшли до AO Buttons / Security, бо черга повна; фронт не губиться, у нормі 0)
  *            DIAG name=security mpu_ok=0|1 mpu_err=<n> mpu_zero=<n> lost=<n> door_retries=<n> door_hold=<n>
  *            DIAG name=env dht_err=<n> bmp_err=<n> warnings=<n> post_failed=<n>
  *            DIAG name=journal pending=<n> max_depth=<n> stored=<n> unsaved=<n> dropped=<n> last_seq=<n>
  *            DIAG name=camlink requested=<n> rejected=<n> ok=<n> failed=<n> timeouts=<n> unknown=<n> no_id=<n> pending=<n>
  *            DIAG name=camera accepted=<n> rejected=<n> stored=<n> capture_err=<n> store_err=<n> pending=0|1
  *            DIAG name=capgate windows=<n> deferred_logger=<n> deferred_env=<n> deferred_storage=<n>
  *              deferred_cmd=<n> unguarded=<n>   (K04: вікно зйомки; друкує Camera_PrintDiag одразу
  *              після рядка camera; відсутній у збірці без camera.c; unguarded мусить бути 0)
  *            DIAG name=i2cbus req=<n> err=<n> nack=<n> rejected=<n> faults=<n> wait_avg_us=<n> wait_max_us=<n>
  *              lock_timeouts=<n> wait_n=<n>   (ЛР5, H02: AO I2cBus; wait — у клієнта від BUS_REQ до BUS_DONE,
  *              для порівняння з mI2c ЛР4; друкує Core/Src/bus_bridge.c, у тестах на ПК рядка немає)
  *            DIAG name=flash req=<n> busy=<n> err=<n> rejected=<n> faults=<n> wait_avg_us=<n> wait_max_us=<n>
  *              lock_timeouts=<n> capture_held=<n> storage_held=<n> wait_n=<n>   (H03: AO Flash; wait — у задачі-
  *              клієнті від FLASH_REQ до FLASH_DONE; capture_held — запитів будь-якого клієнта, які
  *              Flash відклала до кінця вікна зйомки; storage_held — запитів, які Storage сама не
  *              надіслала у вікні)
  *          Нормальний стенд: усі dropped / lost / unsaved / post_failed = 0.
  ******************************************************************************
  */
#include "smartlock_hooks.h"

#include <stdio.h>

#include "ao_flash.h"
#include "ao_i2cbus.h"
#include "camera.h"
#include "platform.h"
#include "sl_buttons.h"
#include "sl_camera_link.h"
#include "sl_env.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "sl_security.h"

/* Без camera.c (тести K08 зі слабкою заглушкою камери) — лише ознака відсутності.
 * GCC не підставляє тіло слабкої функції у виклик, тож сильна з camera.c працює. */
__attribute__((weak)) void Camera_PrintDiag(void)
{
    printf("DIAG name=camera present=0\r\n");
}

/* Сильні версії — Core/Src/bus_bridge.c і storage_bridge.c (лише прошивка) */
__attribute__((weak)) void I2cBus_PrintDiag(void)
{
}

__attribute__((weak)) void Flash_PrintDiag(void)
{
}

void SmartLock_PrintDiag(void)
{
    const sl_camlink_stats_t *cl = SmartLock_CameraLinkStats();
    sl_camlink_stats_t lock_cam;
    uint8_t  lock_state;
    uint32_t ignored = SmartLock_FsmIgnored();
    uint32_t cam_rejected = SmartLock_FsmCameraRejected();
    sl_state_t state = SmartLock_FsmState();
    unsigned pending = SmartLock_CameraLinkPending();

    /* ЛР5 (K03): FSM — AO Lock; рядки ті самі */
    if (SmartLock_LockDiag(&lock_state, &ignored, &cam_rejected, &lock_cam, &pending))
    {
        state = (sl_state_t)lock_state;
        cl = &lock_cam;
    }
    printf("DIAG name=fsm state=%s ignored=%lu cam_rejected=%lu\r\n",
           SmartLock_FsmStateName(state),
           (unsigned long)ignored, (unsigned long)cam_rejected);
    printf("DIAG name=buttons dropped=%lu late=%lu key_lost=%lu key_burst=%lu edges=%lu/%lu/%lu/%lu irq_lost=%lu\r\n",
           (unsigned long)SmartLock_ButtonsDropped(), (unsigned long)SmartLock_ButtonsLate(),
           (unsigned long)Platform_KeyLost(), (unsigned long)Platform_KeyBurst(),
           (unsigned long)Platform_KeyEdgeCount(0U), (unsigned long)Platform_KeyEdgeCount(1U),
           (unsigned long)Platform_KeyEdgeCount(2U), (unsigned long)Platform_KeyEdgeCount(3U),
           (unsigned long)SmartLock_IrqWakeLost());
    printf("DIAG name=security mpu_ok=%u mpu_err=%lu mpu_zero=%lu lost=%lu door_retries=%lu door_hold=%lu\r\n",
           SlSecurity_MpuHealthy() ? 1U : 0U, (unsigned long)SlSecurity_MpuErrors(),
           (unsigned long)SlSecurity_MpuZeroSamples(), (unsigned long)SlSecurity_EventsLost(),
           (unsigned long)SlSecurity_DoorRetries(), (unsigned long)SlSecurity_DoorServoHolds());
    printf("DIAG name=env dht_err=%lu bmp_err=%lu warnings=%lu post_failed=%lu\r\n",
           (unsigned long)SmartLock_EnvDhtErrors(), (unsigned long)SmartLock_EnvBmpErrors(),
           (unsigned long)SmartLock_EnvWarningsPosted(), (unsigned long)SmartLock_EnvPostFailed());
    printf("DIAG name=journal pending=%u max_depth=%u stored=%lu unsaved=%lu dropped=%lu "
           "last_seq=%lu\r\n",
           SmartLock_JournalPending(), SmartLock_JournalMaxDepth(),
           (unsigned long)SmartLock_JournalStored(), (unsigned long)SmartLock_JournalUnsaved(),
           (unsigned long)SmartLock_JournalDropped(), (unsigned long)SmartLock_JournalLastSeq());
    printf("DIAG name=camlink requested=%lu rejected=%lu ok=%lu failed=%lu timeouts=%lu "
           "unknown=%lu no_id=%lu pending=%u\r\n",
           (unsigned long)cl->requested, (unsigned long)cl->rejected, (unsigned long)cl->ok,
           (unsigned long)cl->failed, (unsigned long)cl->timeouts, (unsigned long)cl->unknown,
           (unsigned long)cl->skipped_no_id, pending);
    Camera_PrintDiag();
    I2cBus_PrintDiag();
    Flash_PrintDiag();
}
