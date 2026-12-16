/**
  ******************************************************************************
  * @file    cam_test.c
  * @brief   Буфер кадру, синтетичний кадр і назви статусів для AO Camera (ЛР3 I07 → ЛР5 K05).
  ******************************************************************************
  */
#include "cam_test.h"

#include <string.h>

#include "app_config.h"
#include "app_os.h"
#include "crc32.h"
#include "frames.h"
#include "ov7670.h"
#include "platform.h"

/* Один буфер кадру на всю прошивку (docs/camera.md §2: 38 400 Б, ≈ 29 % RAM) */
static uint8_t     s_frame[CAMERA_FRAME_BYTES];
static size_t      s_frame_bytes;
static uint16_t    s_frame_w = (uint16_t)CAMERA_WIDTH;    /* K04: розміри кадру в буфері (з пропуском — менші) */
static uint16_t    s_frame_h = (uint16_t)CAMERA_HEIGHT;
static bool        s_frame_skip;                          /* K04: кадр знятий із пропуском */
static bool        s_skip = (TBD_CAM_SKIP != 0U);         /* K04: режим читання для наступних кадрів (CAM SKIP) */
static uint32_t    s_frame_event;   /* I09: ID події кадру (0 — стендовий кадр) для CAM EXPORT */
static bool        s_ready;
static uint32_t    s_init_ms;       /* коли камеру налаштовано — відлік сходження AEC/AWB */
static perf_stat_t s_stat = PERF_STAT_INIT("camera");
static perf_stat_t s_store_stat = PERF_STAT_INIT("flash_frame");   /* I09: запис кадру (ЛР5 — AO Camera) */

static const char *dev_name(dev_status_t s)
{
    switch (s)
    {
        case DEV_OK:          return "ok";
        case DEV_ERR_NACK:    return "nack";
        case DEV_ERR_TIMEOUT: return "timeout";
        case DEV_ERR_ID:      return "wrong_id";
        default:              return "err";
    }
}

static const char *cam_name(platform_cam_status_t s)
{
    switch (s)
    {
        case PLATFORM_CAM_OK:                return "ok";
        case PLATFORM_CAM_ERR_OVERFLOW:      return "overflow";
        case PLATFORM_CAM_ERR_VSYNC_TIMEOUT: return "vsync_timeout";
        case PLATFORM_CAM_ERR_HREF_TIMEOUT:  return "href_timeout";
        case PLATFORM_CAM_ERR_PCLK_TIMEOUT:  return "pclk_timeout";
        case PLATFORM_CAM_ERR_SHORT_FRAME:   return "short_frame";
        default:                             return "arg";
    }
}

bool CamTest_AecSettled(void)
{
    return s_ready && ((Platform_Millis() - s_init_ms) >= TBD_CAMERA_AEC_SETTLE_MS);
}

const char *CamTest_StatusName(platform_cam_status_t s)
{
    return cam_name(s);
}

/* I08: синтетичний кадр — 8 кольорових смуг зверху, градієнт сірого знизу.
 * Той самий малюнок генерує tools/frame_decode.py::test_pattern(). */
void CamTest_FillTestPattern(uint8_t *buf, uint16_t width, uint16_t height)
{
    static const uint8_t bars[8][3] = {
        { 255U, 255U, 255U }, { 255U, 255U, 0U }, { 0U, 255U, 255U }, { 0U, 255U, 0U },
        { 255U, 0U, 255U },   { 255U, 0U, 0U },   { 0U, 0U, 255U },   { 0U, 0U, 0U },
    };
    size_t i = 0U;

    if ((buf == NULL) || (width < 2U))
    {
        return;
    }
    for (uint16_t y = 0U; y < height; y++)
    {
        for (uint16_t x = 0U; x < width; x++)
        {
            uint32_t r;
            uint32_t g;
            uint32_t b;
            uint16_t v;

            if (y < (height / 2U))
            {
                const uint8_t *c = bars[((uint32_t)x * 8U) / width];

                r = c[0];
                g = c[1];
                b = c[2];
            }
            else
            {
                r = ((uint32_t)x * 255U) / (uint32_t)(width - 1U);
                g = r;
                b = r;
            }
            v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            buf[i++] = (uint8_t)(v >> 8);       /* RGB565, старший байт першим, як OV7670 */
            buf[i++] = (uint8_t)(v & 0xFFU);
        }
    }
}

static const char *load_name(dev_status_t s)
{
    switch (s)
    {
        case DEV_OK:        return "ok";
        case DEV_ERR_ID:    return "no_frame";
        case DEV_ERR_STATE: return "crc";
        case DEV_ERR_PARAM: return "param";
        default:            return "flash_err";
    }
}

/* Точна причина flash_err у полі err= (#94): значення dev_status_t, не змішане з status= */
static const char *load_err_name(dev_status_t s)
{
    switch (s)
    {
        case DEV_ERR_TIMEOUT: return "timeout";
        case DEV_ERR_BUS:     return "bus";
        case DEV_ERR_NACK:    return "nack";
        default:              return "other";
    }
}

const perf_stat_t *CamTest_Stat(void)
{
    return &s_stat;
}

void CamTest_ResetStats(void)
{
    /* статистику пише задача camera (пр. 1), скидає cmd (пр. 3): секція, щоб не обнулити
     * посеред Perf_StatAdd */
    App_CriticalEnter();
    Perf_StatReset(&s_stat);
    Perf_StatReset(&s_store_stat);
    App_CriticalExit();
}

perf_stat_t *CamTest_StoreStat(void)
{
    return &s_store_stat;
}

const uint8_t *CamTest_Frame(size_t *bytes)
{
    if (bytes != NULL)
    {
        *bytes = s_frame_bytes;
    }
    return s_frame;
}

void CamTest_FrameGeometry(uint16_t *w, uint16_t *h, uint8_t *format)
{
    if (w != NULL)
    {
        *w = s_frame_w;
    }
    if (h != NULL)
    {
        *h = s_frame_h;
    }
    if (format != NULL)
    {
        *format = s_frame_skip ? (uint8_t)FRAME_FORMAT_RGB565_SKIP2 : (uint8_t)FRAME_FORMAT_RGB565;
    }
}

bool CamTest_SkipMode(void)
{
    return s_skip;
}

void CamTest_Reset(void)
{
    s_ready = false;
    s_frame_bytes = 0U;
    s_frame_w = (uint16_t)CAMERA_WIDTH;
    s_frame_h = (uint16_t)CAMERA_HEIGHT;
    s_frame_skip = false;
    s_skip = (TBD_CAM_SKIP != 0U);
    s_frame_event = 0U;
}

/* ---- ЛР5 (K05): буфер кадру для AO Camera (cam_test.h) ---------------------------------- */

uint8_t *CamTest_Buffer(size_t *cap)
{
    if (cap != NULL)
    {
        *cap = sizeof(s_frame);
    }
    return s_frame;
}

void CamTest_SetFrame(size_t bytes, uint16_t w, uint16_t h, bool skip, uint32_t event_id)
{
    s_frame_bytes = bytes;
    s_frame_w = w;
    s_frame_h = h;
    s_frame_skip = skip;
    s_frame_event = event_id;
}

void CamTest_CaptureConfig(platform_cam_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->width             = (uint16_t)CAMERA_WIDTH;
    cfg->height            = (uint16_t)CAMERA_HEIGHT;
    cfg->bytes_per_pixel   = (uint8_t)CAMERA_BPP;
    cfg->irq_lock_per_line = (uint8_t)CAMERA_IRQ_LOCK_PER_LINE;
    cfg->skip              = s_skip ? 1U : 0U;
    cfg->vsync_timeout_us  = TBD_CAMERA_VSYNC_TIMEOUT_US;
    cfg->vsync_min_us      = TBD_CAMERA_VSYNC_MIN_US;
    cfg->href_timeout_us   = TBD_CAMERA_HREF_TIMEOUT_US;
    cfg->pclk_spin_max     = TBD_CAMERA_PCLK_SPIN_MAX;
}

void CamTest_SetReady(bool ok, uint32_t now_ms)
{
    s_ready = ok;
    s_init_ms = now_ms;
}

bool CamTest_Ready(void)
{
    return s_ready;
}

uint32_t CamTest_SettleLeftMs(uint32_t now_ms)
{
    uint32_t age = now_ms - s_init_ms;

    return (age < TBD_CAMERA_AEC_SETTLE_MS) ? (TBD_CAMERA_AEC_SETTLE_MS - age) : 0U;
}

void CamTest_SetSkipMode(bool on)
{
    s_skip = on;
}

uint32_t CamTest_FrameEvent(void)
{
    return s_frame_event;
}

perf_stat_t *CamTest_CaptureStat(void)
{
    return &s_stat;
}

size_t CamTest_MakePattern(void)
{
    CamTest_FillTestPattern(s_frame, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT);
    s_frame_bytes = CAMERA_FRAME_BYTES;
    s_frame_w = (uint16_t)CAMERA_WIDTH;
    s_frame_h = (uint16_t)CAMERA_HEIGHT;
    s_frame_skip = false;
    if (s_skip)
    {
        /* K04 (Д2): у режимі skip еталон — той самий малюнок, прорідений як на кадрі камери
         * (кожен 2-й піксель і кожна 2-га лінія, починаючи з 0): tools/frame_decode.py
         * --expect-test-pattern порівнює саме з таким. Проріджування на місці: адреса
         * призначення ніколи не більша за адресу джерела, тож прямий прохід безпечний. */
        size_t dst = 0U;

        for (uint32_t y = 0U; y < (uint32_t)CAMERA_HEIGHT; y += 2U)
        {
            for (uint32_t x = 0U; x < (uint32_t)CAMERA_WIDTH; x += 2U)
            {
                size_t src = (((size_t)y * (size_t)CAMERA_WIDTH) + x) * CAMERA_BPP;

                for (uint32_t b = 0U; b < (uint32_t)CAMERA_BPP; b++)
                {
                    s_frame[dst++] = s_frame[src + b];
                }
            }
        }
        s_frame_w = (uint16_t)(((uint32_t)CAMERA_WIDTH + 1U) / 2U);
        s_frame_h = (uint16_t)(((uint32_t)CAMERA_HEIGHT + 1U) / 2U);
        s_frame_bytes = dst;
        s_frame_skip = true;
    }
    s_frame_event = 0U;
    return s_frame_bytes;
}

const char *CamTest_DevName(dev_status_t s)
{
    return dev_name(s);
}

const char *CamTest_LoadName(dev_status_t s)
{
    return load_name(s);
}

const char *CamTest_LoadErrName(dev_status_t s)
{
    return load_err_name(s);
}
