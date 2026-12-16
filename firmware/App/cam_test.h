/**
  ******************************************************************************
  * @file    cam_test.h
  * @brief   Спільний буфер кадру OV7670 і допоміжне для AO Camera.
  *
  *          ЛР3 (I07–I09) і ЛР4 знімали кадр блокувальною командою CAM TEST у задачі
  *          cmd. У ЛР5 (K05–K06) усі команди CAM … виконує AO Camera кроками
  *          (ao_camera.c), а тут лишилися: статичний буфер CAMERA_FRAME_BYTES з
  *          геометрією кадру, синтетичний кадр CAM PATTERN, режим CAM SKIP,
  *          статистика STAT name=camera / flash_frame і назви статусів для рядків
  *          CAM,… (формат — docs/camera.md §1).
  ******************************************************************************
  */
#ifndef CAM_TEST_H
#define CAM_TEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "perf.h"
#include "platform.h"

/* true — камера налаштована щонайменше TBD_CAMERA_AEC_SETTLE_MS тому: AEC/AWB зійшлися.
 * Шлях тривоги не чекає сходження, а лише позначає кадр (CAM,photo,...,aec=) */
bool CamTest_AecSettled(void);

/* Тривалість захоплення в тактах DWT (STAT name=camera) */
const perf_stat_t *CamTest_Stat(void);
void CamTest_ResetStats(void);

/* I09: тривалість запису кадру у W25Q64 (STAT name=flash_frame; оновлює AO Camera) */
perf_stat_t *CamTest_StoreStat(void);

/* Останній знятий кадр (bytes — скільки байтів прийнято) */
const uint8_t *CamTest_Frame(size_t *bytes);

/* I08: синтетичний кадр RGB565 (смуги + градієнт), як tools/frame_decode.py::test_pattern() */
void CamTest_FillTestPattern(uint8_t *buf, uint16_t width, uint16_t height);



/* K04: розміри кадру в буфері і його формат для запису у Flash (FRAME_FORMAT_RGB565 або
 * FRAME_FORMAT_RGB565_SKIP2, якщо кадр знятий із пропуском пікселів). Для CAM LOAD — з заголовка. */
void CamTest_FrameGeometry(uint16_t *w, uint16_t *h, uint8_t *format);

/* K04: режим читання наступних кадрів (CAM SKIP 0|1); початково TBD_CAM_SKIP (0). */
bool CamTest_SkipMode(void);




const char *CamTest_StatusName(platform_cam_status_t s);

/* Повторна ініціалізація камери при наступному CAM TEST (тести, перепідключення) */
void CamTest_Reset(void);

/* ---- ЛР5 (K05): буфер кадру для AO Camera ---------------------------------------------
 * У прошивці ЛР5 буфер і камера належать AO Camera (App/ao/ao_camera.c): команди CAM … приходять
 * до неї подіями, SCCB іде через I2cBus, кадр знімається по лініях. Функції нижче нічого не
 * чекають і не друкують — лише дані модуля, щоб формат рядків CAM,… і кадру лишився той самий,
 * що в ЛР3–ЛР4. CamTest_LineCommand() / CamTest_Capture() (блокувальні) — для задачі cmd ЛР4 і
 * тестів App/, у прошивку ЛР5 команди до них не доходять. */

/* Буфер кадру: *cap — розмір (CAMERA_FRAME_BYTES) */
uint8_t *CamTest_Buffer(size_t *cap);

/* Що зараз у буфері: для CAM EXPORT, запису у Flash і CAM,result. bytes = 0 — кадру немає */
void CamTest_SetFrame(size_t bytes, uint16_t w, uint16_t h, bool skip, uint32_t event_id);

/* Параметри кадру для Platform_CameraStart() — ті самі, що в CamTest_Capture(), без колбеків */
void CamTest_CaptureConfig(platform_cam_cfg_t *cfg);

/* Камеру налаштовано (ok) у мить now_ms — для CamTest_AecSettled() і повторної ініціалізації */
void CamTest_SetReady(bool ok, uint32_t now_ms);
bool CamTest_Ready(void);
/* Скільки ще чекати сходження AEC / AWB перед стендовим кадром (CAM TEST), мс */
uint32_t CamTest_SettleLeftMs(uint32_t now_ms);

void CamTest_SetSkipMode(bool on);

/* ID події кадру в буфері (0 — стендовий): CAM EXPORT передає id=… */
uint32_t CamTest_FrameEvent(void);

/* STAT name=camera: тривалість кадру (для AO Camera; CamTest_Stat() — лише читання) */
perf_stat_t *CamTest_CaptureStat(void);

/* CAM PATTERN: синтетичний кадр у буфер з урахуванням режиму skip; повертає кількість байтів */
size_t CamTest_MakePattern(void);

/* Імена для рядків CAM,init / CAM,reg (dev_status_t) і CAM,load (status=, err=) */
const char *CamTest_DevName(dev_status_t s);
const char *CamTest_LoadName(dev_status_t s);
const char *CamTest_LoadErrName(dev_status_t s);

#endif /* CAM_TEST_H */
