/**
  ******************************************************************************
  * @file    cam_test.c
  * @brief   ЛР3 (I07): CAM TEST — ініціалізація OV7670 і захоплення одного кадру.
  ******************************************************************************
  */
#include "cam_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "app_os.h"
#include "capture_gate.h"
#include "crc32.h"
#include "evt.h"
#include "frame_export.h"
#include "frame_store.h"
#include "frames.h"
#include "ov7670.h"
#include "platform.h"
#include "smartlock_hooks.h"

/* Один буфер кадру на всю прошивку (docs/camera.md §2: 38 400 Б, ≈ 29 % RAM) */
static uint8_t     s_frame[CAMERA_FRAME_BYTES];
static size_t      s_frame_bytes;
static uint16_t    s_frame_w = (uint16_t)CAMERA_WIDTH;    /* K04: розміри кадру в буфері (з пропуском — менші) */
static uint16_t    s_frame_h = (uint16_t)CAMERA_HEIGHT;
static bool        s_frame_skip;                          /* K04: кадр знятий із пропуском */
static bool        s_skip = (TBD_CAM_SKIP != 0U);         /* K04: режим читання для наступних кадрів (CAM SKIP) */
static uint32_t    s_frame_event;   /* I09: ID події кадру (0 — стендовий кадр) для CAM EXPORT */
static ov7670_t    s_cam;
static bool        s_ready;
static uint32_t    s_init_ms;       /* коли камеру налаштовано — відлік сходження AEC/AWB */
static uint32_t    s_settle_ms;     /* скільки чекали сходження перед останнім кадром */
/* ЛР4 (K03, правки за рев'ю C2): буфер кадру, DVP і SCCB — один ресурс. CAM TEST / PATTERN / LOAD /
 * REG (задача cmd, пр. 3) можуть витіснити задачу camera (пр. 1) посеред охоронного кадру. Прапорець
 * «зайнято» ставить прохід camera на весь час захоплення і запису і кожна з цих команд на час
 * виконання; хто прийшов другим, дістає CAM,busy (cmd) або відкладає кадр до звільнення (camera —
 * запит не губиться). Повне рішення (черга запитів, м'ютекс на сторінку) — K04. */
static bool        s_busy;
static perf_stat_t s_stat = PERF_STAT_INIT("camera");
static perf_stat_t s_store_stat = PERF_STAT_INIT("flash_frame");   /* I09: запис кадру (camera.c) */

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

/* PID/VER, скидання, CLKRC, таблиця QQVGA RGB565. Друкує CAM,init,... */
static bool cam_init(void)
{
    size_t       n = 0U;
    uint8_t      failed = 0U;
    dev_status_t s = ov7670_init(&s_cam, Platform_SccbRead, Platform_SccbWrite, Platform_DelayMs);

    if (s == DEV_OK)
    {
        const ov7670_reg_t *table = ov7670_qqvga_rgb565_table(&n);

        s = ov7670_configure(&s_cam, table, n, (uint8_t)TBD_CAMERA_CLKRC, &failed);
    }
    printf("CAM,init,status=%s,pid=0x%02X,ver=0x%02X,clkrc=0x%02X,failed_reg=0x%02X\r\n",
           dev_name(s), (unsigned)s_cam.pid, (unsigned)s_cam.ver,
           (unsigned)(TBD_CAMERA_CLKRC & OV7670_CLKRC_MASK), (unsigned)failed);
    s_ready = (s == DEV_OK);
    s_init_ms = Platform_Millis();
    return s_ready;
}

void CamTest_Init(void)
{
    if (!s_ready)
    {
        (void)cam_init();
    }
}

bool CamTest_AecSettled(void)
{
    return s_ready && ((Platform_Millis() - s_init_ms) >= TBD_CAMERA_AEC_SETTLE_MS);
}

/* Лише для стендової команди CAM TEST: автоматика датчика працює сама з моменту
 * налаштування, кадр раніше ніж через TBD_CAMERA_AEC_SETTLE_MS був би пересвічений —
 * дочекатися решти. У шляху тривоги (camera.c) НЕ чекаємо: Super Loop не можна
 * блокувати на секунди (кнопки, PIR, журнал); там кадр знімається одразу, а
 * CAM,photo позначає його aec=settling. */
static void wait_settle(void)
{
    uint32_t age = Platform_Millis() - s_init_ms;

    s_settle_ms = 0U;
    if (age < TBD_CAMERA_AEC_SETTLE_MS)
    {
        s_settle_ms = TBD_CAMERA_AEC_SETTLE_MS - age;
        Platform_DelayMs(s_settle_ms);
    }
}

/* K04: вікно зйомки відкривають колбеки Platform_CameraCapture, а не цей файл навколо виклику:
 * після пошуку VSYNC (on_frame_start), у проміжку після кожної прочитаної лінії (on_line_end) і
 * після останньої (on_frame_end; парно з on_frame_start за будь-якого результату). Якщо кадр не
 * почався (VSYNC_TIMEOUT), вікно не відкривається взагалі. */
static void cb_frame_start(void)
{
    CaptureGate_Begin();
}

static void cb_line_end(uint32_t next_line_us)
{
    CaptureGate_LineGap(next_line_us);
}

static void cb_frame_end(void)
{
    CaptureGate_End();
}

/* K04 (інваріант): статичні s_cap_* і буфер кадру безпечні лише під CamTest_BusyEnter(); виклик
 * CamTest_Capture без нього лічиться (DIAG name=capgate unguarded=…, тест) — нормальний стенд 0 */
static uint32_t s_unguarded;

uint32_t CamTest_UnguardedCaptures(void)
{
    return s_unguarded;
}

/* I09: захоплення в спільний буфер — і для CAM TEST, і для задачі camera.
 * Камера ініціалізується при першому виклику (рядок CAM,init). */
bool CamTest_Capture(platform_cam_status_t *status, platform_cam_result_t *res)
{
    const platform_cam_cfg_t cfg = {
        .width             = (uint16_t)CAMERA_WIDTH,
        .height            = (uint16_t)CAMERA_HEIGHT,
        .bytes_per_pixel   = (uint8_t)CAMERA_BPP,
        .irq_lock_per_line = (uint8_t)CAMERA_IRQ_LOCK_PER_LINE,
        .skip              = s_skip ? 1U : 0U,
        .vsync_timeout_us  = TBD_CAMERA_VSYNC_TIMEOUT_US,
        .vsync_min_us      = TBD_CAMERA_VSYNC_MIN_US,
        .href_timeout_us   = TBD_CAMERA_HREF_TIMEOUT_US,
        .pclk_spin_max     = TBD_CAMERA_PCLK_SPIN_MAX,
        .on_frame_start    = cb_frame_start,
        .on_line_end       = cb_line_end,
        .on_frame_end      = cb_frame_end,
    };
    platform_cam_status_t st;

    if ((status == NULL) || (res == NULL))
    {
        return false;
    }
    if (!s_busy)
    {
        s_unguarded++;
    }
    memset(res, 0, sizeof(*res));
    *status = PLATFORM_CAM_ERR_ARG;
    if (!s_ready && !cam_init())
    {
        return false;               /* камера не відповідає по SCCB — кадру немає */
    }
    Evt_Log("capture_start");
    /* K04: вікно зйомки — лише читання ліній (пошук VSYNC, запис у Flash і друк — поза ним).
     * Логер, env, storage і cmd у вікні нічого не починають (capture_gate.h). */
    st = Platform_CameraCapture(&cfg, s_frame, sizeof(s_frame), res);
#if CAMERA_RGB565_SWAP
    ov7670_rgb565_swap_bytes(s_frame, res->bytes);   /* датчик: молодший байт першим */
#endif
    Evt_Log("capture_done");
    CaptureGate_NoteLateLines(res->late_lines);

    s_frame_bytes = res->bytes;
    s_frame_w = res->width;
    s_frame_h = res->height;
    s_frame_skip = s_skip;
    s_frame_event = 0U;
    *status = st;
    if (st == PLATFORM_CAM_OK)
    {
        Perf_StatAdd(&s_stat, res->cycles);
    }
    return st == PLATFORM_CAM_OK;
}

void CamTest_SetFrameEvent(uint32_t event_id)
{
    s_frame_event = event_id;
}

const char *CamTest_StatusName(platform_cam_status_t s)
{
    return cam_name(s);
}

static void cam_capture(void)
{
    platform_cam_result_t r;
    platform_cam_status_t st;

    if (!s_ready && !cam_init())
    {
        return;                     /* init не вдався: причина вже в CAM,init */
    }
    wait_settle();
    if (!CamTest_Capture(&st, &r) && (st == PLATFORM_CAM_ERR_ARG) && !s_ready)
    {
        return;                     /* init не вдався: причина вже в CAM,init */
    }
    printf("CAM,result,status=%s,bytes=%lu,lines=%u,short=%u,vglitch=%u,capture_us=%lu,"
           "crc=0x%08lX,settle_ms=%lu%s\r\n",
           cam_name(st), (unsigned long)r.bytes, (unsigned)r.lines, (unsigned)r.short_lines,
           (unsigned)r.vsync_glitches, (unsigned long)Perf_CyclesToUs(r.cycles),
           (unsigned long)crc32_compute(s_frame, s_frame_bytes), (unsigned long)s_settle_ms,
           s_skip ? ",skip=2" : "");
}

/* CAM REG <hex>          — прочитати регістр OV7670
 * CAM REG <hex> <hex>    — записати і прочитати назад
 * Підбір експозиції / балансу білого на стенді без перепрошивки (H14). Зміна живе до
 * скидання або наступної ініціалізації камери. */
static void cam_reg(const char *arg)
{
    char         *end = NULL;
    unsigned long reg = strtoul(arg, &end, 16);
    unsigned long val = 0UL;
    bool          wr  = false;
    uint8_t       rd  = 0U;
    dev_status_t  s   = DEV_OK;

    if ((end == arg) || (reg > 0xFFUL))
    {
        printf("CAM,reg,status=param\r\n");
        return;
    }
    while (*end == ' ')
    {
        end++;
    }
    if (*end != '\0')
    {
        const char *v = end;

        val = strtoul(v, &end, 16);
        if ((end == v) || (*end != '\0') || (val > 0xFFUL))
        {
            printf("CAM,reg,status=param\r\n");
            return;
        }
        wr = true;
    }
    if (!s_ready && !cam_init())
    {
        return;                     /* причина — у CAM,init */
    }
    if (wr)
    {
        s = ov7670_write_reg(&s_cam, (uint8_t)reg, (uint8_t)val);
    }
    if (s == DEV_OK)
    {
        s = ov7670_read_reg(&s_cam, (uint8_t)reg, &rd);
    }
    printf("CAM,reg,op=%s,reg=0x%02lX,val=0x%02X,status=%s\r\n", wr ? "write" : "read", reg,
           (unsigned)rd, dev_name(s));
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

static void cam_load(const char *arg)
{
    char *end = NULL;
    unsigned long id = strtoul(arg, &end, 10);
    frame_header_t h;
    dev_status_t st;
    bool flash_err;

    memset(&h, 0, sizeof(h));
    if ((end == arg) || (*end != '\0'))
    {
        st = DEV_ERR_PARAM;
    }
    else
    {
        st = FrameStore_GetOps()->read_frame((uint32_t)id, &h, s_frame, sizeof(s_frame));
    }
    if (st == DEV_OK)
    {
        s_frame_bytes = h.data_len;
        s_frame_w = h.width;
        s_frame_h = h.height;
        s_frame_skip = (h.format == FRAME_FORMAT_RGB565_SKIP2);
        s_frame_event = h.event_seq;
    }
    else
    {
        s_frame_bytes = 0U;         /* буфер міг бути частково перезаписаний */
        s_frame_event = 0U;
    }
    flash_err = (strcmp(load_name(st), "flash_err") == 0);
    printf("CAM,load,frame=%lu,status=%s,event=%lu,w=%u,h=%u,len=%lu,crc=0x%08lX%s%s\r\n", id,
           load_name(st), (unsigned long)h.event_seq, (unsigned)h.width, (unsigned)h.height,
           (unsigned long)s_frame_bytes, (unsigned long)crc32_compute(s_frame, s_frame_bytes),
           flash_err ? ",err=" : "", flash_err ? load_err_name(st) : "");
}

bool CamTest_BusyEnter(void)
{
    bool ok;

    App_CriticalEnter();
    ok = !s_busy;
    s_busy = true;
    App_CriticalExit();
    return ok;
}

void CamTest_BusyRelease(void)
{
    App_CriticalEnter();
    s_busy = false;
    App_CriticalExit();
}

void CamTest_BusyExit(void)
{
    CamTest_BusyRelease();
    /* K04: кадр тривоги міг чекати, поки команда CAM … звільнить буфер, — розбудити camera.
     * Прохід camera сам викликає BusyExit після кадру, і тоді запиту вже немає: не будимо. */
    if (SmartLock_CameraPending())
    {
        App_OsWake(APP_TASK_CAMERA);
    }
}

bool CamTest_Busy(void)
{
    return s_busy;
}

/* Почати команду над буфером кадру: true — можна, прапорець «зайнято» поставлено (зняти
 * CamTest_BusyExit()). Інакше CAM,busy уже надруковано. Буфер кадру не змінюється, поки
 * йде експорт (I08), а у ЛР4 ще й поки його заповнює задача camera. */
static bool begin_op(const char *op, bool check_export)
{
    if (!CamTest_BusyEnter())
    {
        printf("CAM,busy,op=%s,reason=capture\r\n", op);
        return false;
    }
    if (check_export && FrameExport_Busy())
    {
        CamTest_BusyExit();
        printf("CAM,busy,op=%s,reason=export\r\n", op);
        return false;
    }
    return true;
}

bool CamTest_LineCommand(const char *line)
{
    if (line == NULL)
    {
        return false;
    }
    if (strcmp(line, "CAM TEST") == 0)
    {
        if (begin_op("test", true))
        {
            cam_capture();
            CamTest_BusyExit();
        }
        return true;
    }
    if (strcmp(line, "CAM PATTERN") == 0)
    {
        /* I08: відомий кадр без камери — перевірка передачі й відновлення на ПК */
        if (begin_op("pattern", true))
        {
            (void)CamTest_MakePattern();
            printf("CAM,pattern,bytes=%lu,crc=0x%08lX%s\r\n", (unsigned long)s_frame_bytes,
                   (unsigned long)crc32_compute(s_frame, s_frame_bytes), s_skip ? ",skip=2" : "");
            CamTest_BusyExit();
        }
        return true;
    }
    if (strncmp(line, "CAM LOAD ", 9U) == 0)
    {
        /* I09: кадр із W25Q64 за frame_id назад у буфер (після рестарту теж) —
         * далі CAM EXPORT передає його на ПК з id = event_seq із заголовка */
        if (begin_op("load", true))
        {
            cam_load(line + 9);
            CamTest_BusyExit();
        }
        return true;
    }
    if (strncmp(line, "CAM REG ", 8U) == 0)
    {
        if (begin_op("reg", false))   /* SCCB спільний із захопленням, експорт йому не заважає */
        {
            cam_reg(line + 8);
            CamTest_BusyExit();
        }
        return true;
    }
    if ((strncmp(line, "CAM SKIP", 8U) == 0) && ((line[8] == '\0') || (line[8] == ' ')))
    {
        /* K04: режим читання кадру — 0 усе (за замовчуванням), 1 кожен 2-й піксель і лінія.
         * Без параметра (і з самими пробілами після команди) — лише показати. Змінюється між
         * кадрами, тож не під час захоплення. */
        const char *arg = line + 8;

        while (*arg == ' ')
        {
            arg++;
        }
        if (begin_op("skip", false))
        {
            if (*arg == '\0')
            {
                printf("CAM,skip,mode=%u\r\n", s_skip ? 1U : 0U);
            }
            else if ((strcmp(arg, "0") == 0) || (strcmp(arg, "1") == 0))
            {
                s_skip = (*arg == '1');
                printf("CAM,skip,mode=%u\r\n", s_skip ? 1U : 0U);
            }
            else
            {
                printf("CAM,skip,status=param\r\n");
            }
            CamTest_BusyExit();
        }
        return true;
    }
    if (strcmp(line, "CAM EXPORT") == 0)
    {
        /* I08: останній кадр (CAM TEST або CAM PATTERN) на ПК — FRAME_BEGIN/FRM/FRAME_END */
        if (CamTest_Busy())
        {
            printf("CAM,busy,op=export,reason=capture\r\n");   /* буфер зараз заповнюється */
        }
        else if ((s_frame_bytes == 0U) ||
                 (s_frame_bytes != ((size_t)s_frame_w * s_frame_h * CAMERA_BPP)))
        {
            printf("CAM,export,status=no_frame\r\n");   /* кадру немає або він неповний */
        }
        else if (!FrameExport_StartEx(s_frame, (uint32_t)s_frame_bytes, s_frame_event, s_frame_w,
                                      s_frame_h, s_frame_skip))
        {
            printf("CAM,busy,op=export,reason=export\r\n");
        }
        return true;
    }
    return false;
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

bool CamTest_FrameLocked(void)
{
    return FrameExport_Busy();
}

void CamTest_Reset(void)
{
    s_busy = false;
    s_unguarded = 0U;
    s_ready = false;
    s_frame_bytes = 0U;
    s_frame_w = (uint16_t)CAMERA_WIDTH;
    s_frame_h = (uint16_t)CAMERA_HEIGHT;
    s_frame_skip = false;
    s_skip = (TBD_CAM_SKIP != 0U);
    s_frame_event = 0U;
    memset(&s_cam, 0, sizeof(s_cam));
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
