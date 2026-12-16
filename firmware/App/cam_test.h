/**
  ******************************************************************************
  * @file    cam_test.h
  * @brief   ЛР3 (I07): команда запуску камери на платі — CAM TEST.
  *
  *          CAM TEST ініціалізує OV7670 по SCCB (PID/VER, скидання, CLKRC,
  *          таблиця QQVGA RGB565) і знімає один кадр через
  *          Platform_CameraCapture() у статичний буфер CAMERA_FRAME_BYTES.
  *          Друкує (docs/camera.md §1, інструкція — §7):
  *            CAM,init,status=..,pid=0x..,ver=0x..,clkrc=0x..,failed_reg=0x..
  *            CAM,result,status=..,bytes=..,lines=..,short=..,vglitch=..,
  *                       capture_us=..,crc=0x........
  *          і подієві мітки EVT capture_start / capture_done (metrics-spec §3.3).
  *          Тривалість захоплення — у STATS рядком STAT name=camera.
  *
  *          I09: CAM LOAD <frame_id> — кадр із W25Q64 назад у буфер (CAM,load,...,
  *          event=<event_seq>); CAM EXPORT передає його з id = ID події.
  *
  *          K04: CAM SKIP [0|1] — режим читання з пропуском кожного 2-го пікселя і лінії
  *          (80 × 60); за замовчуванням 0, як у ЛР3. У режимі 1 рядки CAM,result і
  *          CAM,photo мають у кінці «,skip=2», FRAME_BEGIN — « skip=2».
  *
  *          I08: CAM PATTERN — синтетичний кадр у той самий буфер (без камери);
  *          CAM EXPORT — передача останнього кадру на ПК (frame_export.c,
  *          tools/frame_decode.py). Поки йде експорт, CAM TEST / CAM PATTERN
  *          відповідають CAM,busy і буфер не змінюють. Те саме, поки його заповнює
  *          задача camera (ЛР4): CAM,busy,op=<тест|pattern|load|reg|export>,reason=capture.
  *
  *          Команда блокує цикл на час кадру (до ~1 с при CLKRC = 0x0F) — це
  *          стендова перевірка для H14. Задача камери в Super Loop і передача
  *          кадру на ПК — картки I08–I09; вони використовують той самий буфер.
  ******************************************************************************
  */
#ifndef CAM_TEST_H
#define CAM_TEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "perf.h"
#include "platform.h"

/* true — рядок оброблено (CAM TEST); false — це не команда камери */
bool CamTest_LineCommand(const char *line);

/* ЛР3: налаштувати камеру при старті (App_Init), щоб AEC/AWB встигли зійтися до
 * першої тривоги. Друкує CAM,init; якщо камери немає — повтор при першому кадрі. */
void CamTest_Init(void);

/* true — камера налаштована щонайменше TBD_CAMERA_AEC_SETTLE_MS тому: AEC/AWB зійшлися.
 * Шлях тривоги не чекає сходження, а лише позначає кадр (CAM,photo,...,aec=) */
bool CamTest_AecSettled(void);

/* Тривалість захоплення в тактах DWT (STAT name=camera) */
const perf_stat_t *CamTest_Stat(void);
void CamTest_ResetStats(void);

/* I09: тривалість запису кадру у W25Q64 (STAT name=flash_frame; оновлює camera.c) */
perf_stat_t *CamTest_StoreStat(void);

/* Останній знятий кадр (bytes — скільки байтів прийнято) */
const uint8_t *CamTest_Frame(size_t *bytes);

/* I08: синтетичний кадр RGB565 (смуги + градієнт), як tools/frame_decode.py::test_pattern() */
void CamTest_FillTestPattern(uint8_t *buf, uint16_t width, uint16_t height);

/* I09: один кадр у спільний буфер (init камери при першому виклику, EVT capture_*,
 * STAT camera). true — кадр повний; *status — статус Platform_CameraCapture(), а якщо
 * камера не відповіла по SCCB — PLATFORM_CAM_ERR_ARG (причина в рядку CAM,init). */
bool CamTest_Capture(platform_cam_status_t *status, platform_cam_result_t *res);

/* K04: скільки разів CamTest_Capture викликали без CamTest_BusyEnter() (порушення інваріанта:
 * буфер кадру і стан вікна зйомки — один ресурс). У нормальній роботі 0; друкується в DIAG. */
uint32_t CamTest_UnguardedCaptures(void);

/* K04: розміри кадру в буфері і його формат для запису у Flash (FRAME_FORMAT_RGB565 або
 * FRAME_FORMAT_RGB565_SKIP2, якщо кадр знятий із пропуском пікселів). Для CAM LOAD — з заголовка. */
void CamTest_FrameGeometry(uint16_t *w, uint16_t *h, uint8_t *format);

/* K04: режим читання наступних кадрів (CAM SKIP 0|1); початково TBD_CAM_SKIP (0). */
bool CamTest_SkipMode(void);

/* I09: кадр у буфері належить події event_id — CAM EXPORT передасть id=event_id */
void CamTest_SetFrameEvent(uint32_t event_id);

/* true — буфер кадру зайнятий експортом (I08), знімати в нього не можна */
bool CamTest_FrameLocked(void);

/* ЛР4 (K03): буфер кадру, DVP і SCCB — один ресурс для задачі camera і команд CAM … (cmd).
 * BusyEnter() — true: ресурс вільний, тепер зайнятий вами (потім обов'язково BusyExit());
 * false: зайнято іншою задачею — команда відповідає CAM,busy,op=…,reason=capture, прохід
 * camera відкладає кадр до наступного проходу. Прапорець ставиться під App_CriticalEnter. */
bool CamTest_BusyEnter(void);
void CamTest_BusyExit(void);
/* K04: звільнити ресурс БЕЗ пробудження camera — для самої camera, яка його лише що взяла і
 * віддає назад (буфер зайнятий експортом): пробудження самої себе крутило б цикл без блокування
 * весь експорт (С2). Повтор дає TBD_CAMERA_RETRY_MS, кінець експорту будить у frame_export.c. */
void CamTest_BusyRelease(void);
bool CamTest_Busy(void);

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
