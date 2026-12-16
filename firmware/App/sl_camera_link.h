/**
  ******************************************************************************
  * @file    sl_camera_link.h
  * @brief   ЛР3 (K02 → K08/I10): зв'язок охоронної події з фото (FR-07, FR-08).
  *
  *          ЛР5 (K05, K06): кожна MOTION / TAMPER у LOCKED дає рівно один запис PHOTO або
  *          PHOTO_ERR з ref = ID події — це веде AO Lock (ao_lock.c), кадр знімає AO Camera.
  *          ЛР3–ЛР4 робили те саме тут (SmartLock_CameraLinkStart / OnCameraResult). Лишилися
  *          спільні типи, параметри і статистика для рядка DIAG name=camlink.
  ******************************************************************************
  */
#ifndef SL_CAMERA_LINK_H
#define SL_CAMERA_LINK_H

#include <stdbool.h>
#include <stdint.h>

/* TBD: PRD не задає. Скільки запитів чекають результату одночасно. Камера знімає
 * один кадр за раз (tasks.md §4), але MOTION + TAMPER приходять в одному
 * проході, а результат — через 1–2 проходи; 4 — запас. */
#define TBD_CAMLINK_PENDING_MAX    4U

/* TBD: PRD не задає. Скільки чекати результату після запиту. Розрахунок
 * tasks.md §5: захоплення 0,53–1,07 с + запис кадру 0,6 с типово / 4,6 с у
 * найгіршому (datasheet) + проходи інших задач; 10 с — з запасом. Уточнити за
 * вимірами H14 / I09. ЛР5 (H06): збірка сценарію 36 задає 200 мс — коротше за зйомку. */
#ifndef TBD_CAM_RESULT_TIMEOUT_MS
#define TBD_CAM_RESULT_TIMEOUT_MS  10000U
#endif

/* Статус зйомки: SL_LOG_PHOTO_ERR.arg. OK — лише в SmartLock_OnCameraResult().
 * Значення — частина формату журналу: нові додавати в кінець. */
typedef enum
{
    SL_CAM_OK = 0,
    SL_CAM_ERR_REJECTED,   /* камера не прийняла запит: зайнята або її немає */
    SL_CAM_ERR_CAPTURE,    /* камера не отримала кадр (SCCB, VSYNC, тайм-аут захоплення) */
    SL_CAM_ERR_STORE,      /* кадр отримано, але не збережено у Flash (H10) */
    SL_CAM_ERR_TIMEOUT,    /* результат не прийшов за TBD_CAM_RESULT_TIMEOUT_MS */
    SL_CAM_STATUS_COUNT
} sl_cam_status_t;

typedef struct
{
    uint32_t requested;         /* запитів до камери (SmartLock_CameraRequest викликано) */
    uint32_t rejected;          /* камера не прийняла (+ список повний) */
    uint32_t ok;                /* PHOTO записано */
    uint32_t failed;            /* PHOTO_ERR від камери (CAPTURE / STORE) */
    uint32_t timeouts;          /* PHOTO_ERR за тайм-аутом */
    uint32_t unknown;           /* результат для ID, якого ніхто не чекає (в т. ч. після
                                 * тайм-ауту: кадр тоді, ймовірно, є у Flash без посилання) */
    uint32_t skipped_no_id;     /* подію не записано в журнал — кадр не запитано */
} sl_camlink_stats_t;

/* ЛР5: дані рядків DIAG name=fsm і name=camlink від AO Lock (state — sl_state_t з sl_fsm.h).
 * Сильна — App/ao/ao_lock.c, слабка (sl_camera_link.c) — false: Lock немає, рядки з нулями. Кадр
 * Lock просить у AO Camera подією CAPTURE_REQ (K05), а не через цей модуль. */
bool SmartLock_LockDiag(uint8_t *state, uint32_t *ignored, uint32_t *cam_rejected,
                        sl_camlink_stats_t *cam, unsigned *pending);


/* Повтор запису PHOTO / PHOTO_ERR, коли FIFO журналу була повна, мс */
#ifndef TBD_CAMLINK_RETRY_MS
#define TBD_CAMLINK_RETRY_MS       10U
#endif


#endif /* SL_CAMERA_LINK_H */
