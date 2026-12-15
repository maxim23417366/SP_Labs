/**
  ******************************************************************************
  * @file    ao_lock.h
  * @brief   ЛР5 (K03): AO Lock — ієрархічна машина станів замка замість задачі fsm і
  *          модулів sl_fsm.c / sl_camera_link.c ЛР4 (docs/qp-design.md §5.1).
  *
  *          Стани (FR-01: UNLOCKED, EXIT_DELAY, LOCKED):
  *            lock                      суперстан усіх: DOOR_*, ENV_WARNING, результат кадру
  *              unlocked                LOCK_REQ → locking
  *              locking                 EXIT_DELAY; LOCK_REQ ігнорується (E2E-01)
  *                exit_delay            EXIT_TIMEOUT 15 с: двері зачинені → locked, інакше → waiting_door
  *                waiting_door          DOOR_CLOSED → locked, без нового відліку (FR-13)
  *              locked                  CODE_OK → unlocked, CODE_WRONG, DOOR_OPEN → FORCED_OPEN
  *                armed                 MOTION / TAMPER → журнал з replyTo, LOG_ID → запит кадру → alarm
  *                alarm                 кадр знімається: нова тривога — журнал і PHOTO_ERR (камера зайнята)
  *
  *          Виходи: засувка (Platform_ServoSetPulseUs), журнал — подією LOG до Storage
  *          (Storage_post), кадр — до камери. До K05 камера — задача ЛР4: запит —
  *          SmartLock_CameraRequest(), результат — SmartLock_OnCameraResult() → подія CAPTURE_DONE.
  *          Формати журналу, EVT і DIAG ті самі, що в ЛР4.
  ******************************************************************************
  */
#ifndef AO_LOCK_H
#define AO_LOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "ao.h"
#include "event_queue.h"
#include "sl_camera_link.h"

/* Подія входу замка: LOCK_REQ, MOTION, TAMPER, DOOR_*, CODE_*, ENV_WARNING.
 * arg — як у sl_event_t ЛР3–ЛР4 (для LOCK_REQ — Platform_Millis() прийнятого B1). */
typedef struct
{
    QEvt     super;
    uint32_t arg;
    uint32_t t_cycles;   /* DWT у момент SmartLock_PostEvent — STAT evq_wait, як у ЛР4 */
    uint8_t  type;       /* sl_event_type_t — ім'я EVT name=fsm_<подія> */
} LockEvt;

/* Результат кадру від камери (до K05 — міст з задачі camera ЛР4) */
typedef struct
{
    QEvt     super;
    uint32_t event_id;   /* ID запису тривоги в журналі */
    uint32_t frame_id;   /* ID кадру у FrameStore; лише для SL_CAM_OK */
    uint8_t  status;     /* sl_cam_status_t */
} CaptureDoneEvt;

/* Лічильники для DIAG (вимірювальні, методичка §4.1 п. 4): пише лише Lock */
typedef struct
{
    uint32_t ignored;        /* подія не має сенсу в поточному стані */
    uint32_t cam_rejected;   /* камера не прийняла запит (подія в журналі була) */
    sl_camlink_stats_t cam;  /* ті самі поля, що DIAG name=camlink у ЛР4 */
    uint32_t early_dropped;  /* події задач ЛР4 з кільця до старту Lock, що не влізли в його чергу */
} lock_stats_t;

void        Lock_ctor(void);
const char *Lock_StateName(void);           /* UNLOCKED / EXIT_DELAY / LOCKED — для DIAG */
void        Lock_Stats(lock_stats_t *out);

#endif /* AO_LOCK_H */
