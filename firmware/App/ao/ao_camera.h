/**
  ******************************************************************************
  * @file    ao_camera.h
  * @brief   ЛР5 (K05): AO Camera — власник DVP, OV7670 і буфера кадру (qp-design.md §4.5).
  *
  *          Найнижчий пріоритет (1): кадр ≈ 1 с і запис ≈ 0,85 с витісняють усі. Довгі операції
  *          поділено на кроки, AO ніде не чекає:
  *            configuring  SCCB через I2cBus: PID, VER, скидання (пауза 30 мс — часова подія),
  *                         CLKRC, таблиця QQVGA RGB565 — по одному BUS_REQ за крок;
  *            settling     лише CAM TEST: сходження AEC / AWB після налаштування;
  *            capturing    searching — VSYNC опитується порціями ≤ TBD_CAMERA_SEARCH_SLICE_US з
  *                         CHUNK собі (поки шукаємо, працює кожен вищий AO); lines — одна лінія
  *                         за крок (≈ 1,7 мс під PRIMASK, §6 qp-design), між лініями LINE_DUE;
  *            flashing     запис кадру (FrameIo, сторінка за обмін) або CAM LOAD через AO Flash;
  *            reg          CAM REG через I2cBus.
  *
  *          Lock → CAPTURE_REQ{alarm_id}; рівно один CAPTURE_DONE на запит, якщо Lock не надіслав
  *          CANCEL (тайм-аут 10 с). Камера зайнята командою CAM … або буфер експортується — запит
  *          тривоги чекає (QActive_defer), не відкидається, як у ЛР4; другий такий — REJECTED.
  *          Запізнілі BUS_DONE / FLASH_DONE / LINE_DUE / CHUNK в idle ігноруються (сценарій 9.3.6).
  *
  *          Команди CAM TEST / PATTERN / LOAD / REG / SKIP / EXPORT приходять від Console подією
  *          CAM_CMD; рядки CAM,… — як у ЛР3–ЛР4, через AoLog; кінець команди — CMD_DONE до Console.
  *
  *          Вікно зйомки (§6.1): від знайденого VSYNC до останньої лінії — CaptureGate_Begin/End
  *          (BSP: підняття пріоритету задачі до 10, CAPTURE_WIN_OPEN / CLOSE, догін тіків).
  ******************************************************************************
  */
#ifndef AO_CAMERA_H
#define AO_CAMERA_H

#include <stdbool.h>
#include <stdint.h>

#include "ao_events.h"
#include "camera.h"

#ifndef TBD_CAMERA_SEARCH_SLICE_US
#define TBD_CAMERA_SEARCH_SLICE_US  500U    /* найдовший крок пошуку VSYNC */
#endif
#ifndef TBD_CAMERA_OP_TIMEOUT_MS
#define TBD_CAMERA_OP_TIMEOUT_MS    8000U   /* кадр: пошук VSYNC до 3 × 1,5 с + 1,04 с ліній; запис ≈ 0,85 с */
#endif
#ifndef TBD_CAMERA_SCCB_TIMEOUT_MS
#define TBD_CAMERA_SCCB_TIMEOUT_MS  2000U   /* усе налаштування: ≈ 130 обмінів по < 1 мс + 30 мс */
#endif
#ifndef TBD_CAMERA_WAKE_MARGIN_US
#define TBD_CAMERA_WAKE_MARGIN_US   1000U   /* = TBD_CAPTURE_WAKE_MARGIN_US ЛР4: прокинутись раніше за HREF */
#endif

typedef struct
{
    uint32_t sccb_err;       /* налаштувань OV7670, що не вдались */
    uint32_t search_steps;   /* кроків пошуку VSYNC */
    uint32_t line_steps;     /* кроків-ліній */
    uint32_t line_due;       /* наступна лінія за LINE_DUE (спали) */
    uint32_t line_chunk;     /* наступна лінія одразу, CHUNK (оцінки немає або проміжок < тіка) */
    uint32_t cancelled;      /* CANCEL від Lock */
    uint32_t cmds;           /* команд CAM … */
    uint32_t cmd_busy;       /* відповідей CAM,busy */
    uint32_t log_lost;       /* рядків CAM,…, яких Console не прийняла */
    uint32_t line_max_cyc;   /* найдовший крок-лінія, такти DWT (§6 qp-design: ≈ 1,7 мс) */
} camera_ao_stats_t;

void Camera_ctor(void);

/* Лише для діагностики (тести): кроки AO і лічильники кадрів тривоги (DIAG name=camera) */
void Camera_AoStats(camera_ao_stats_t *out);
void Camera_AlarmStats(camera_stats_t *out);

#endif /* AO_CAMERA_H */
