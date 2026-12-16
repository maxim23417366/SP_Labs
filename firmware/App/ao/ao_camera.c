/**
  ******************************************************************************
  * @file    ao_camera.c
  * @brief   ЛР5 (K05): AO Camera (див. ao_camera.h). Логіка кадру тривоги — та сама, що в
  *          camera.c / cam_test.c ЛР4 (рядки CAM,photo / CAM,result / CAM,init / CAM,load /
  *          CAM,reg, EVT capture_* / flash_wr_*, STAT camera / flash_frame), але без жодного
  *          очікування в кроці: SCCB — подіями I2cBus, кадр — лініями, запис — сторінками Flash.
  ******************************************************************************
  */
#include "ao_camera.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ao_i2cbus.h"
#include "ao_log.h"
#include "app_config.h"
#include "cam_test.h"
#include "camera.h"
#include "capture_gate.h"
#include "crc32.h"
#include "evt.h"
#include "flash_client.h"
#include "frame_export.h"
#include "frame_io.h"
#include "frames.h"
#include "ov7670.h"
#include "perf.h"
#include "platform.h"
#include "sl_camera_link.h"

/* Сценарій 9.3.3 A (H06, збірка QP-33-capture-one-step): 1 — усі лінії кадру одним кроком, без вікна
 * зйомки (пріоритет Camera не піднімається), PB2 на час кроку; мітка cam_stopped, коли Camera нарешті
 * обробила CANCEL від Lock (пара до cam_cancel у Lock). 0 — звичайна Camera, крок на лінію */
#ifndef QP_SCN_CAMERA_ONE_STEP
#define QP_SCN_CAMERA_ONE_STEP  0
#endif

/* Що робить камера зараз: від цього залежить, куди повертатись після налаштування й кадру */
typedef enum
{
    JOB_NONE = 0,    /* налаштування при старті */
    JOB_ALARM,       /* кадр тривоги: зйомка → запис → CAPTURE_DONE */
    JOB_TEST,        /* CAM TEST */
    JOB_LOAD,        /* CAM LOAD */
    JOB_REG          /* CAM REG */
} cam_job_t;

/* Кроки налаштування OV7670 (ov7670_init + ov7670_configure ЛР3) */
enum
{
    CFG_PID = 0,
    CFG_VER,
    CFG_RESET,
    CFG_CLKRC,
    CFG_TABLE        /* далі — рядки таблиці QQVGA RGB565 */
};

typedef struct
{
    QActive  super;
    QTimeEvt lineDue;     /* LINE_DUE: до наступної лінії кадру */
    QTimeEvt opTimeout;   /* OP_TIMEOUT: налаштування, кадр, запис */
    QTimeEvt wait;        /* CAM_WAIT: пауза після скидання, сходження AEC, повтор відкладеного */
    QTimeEvt flashPoll;   /* FLASH_POLL: Flash ще зайнята */
    QEQueue  deferred;    /* запит тривоги, що чекає кінця команди чи експорту */
    QEvtPtr  deferredSto[1];

    uint8_t  job;         /* cam_job_t */
    uint32_t alarm_id;    /* JOB_ALARM: запис тривоги */
    uint16_t tag;         /* tag запиту I2cBus у польоті */
    uint32_t deferred_id; /* останній відкладений запит: DIAG deferred — раз на запит, як у ЛР4 */
    /* Подія, вже поставлена в чергу, переживає disarm і перехід: стара OP_TIMEOUT / CAM_WAIT / CHUNK
     * не має діяти в новому стані */
    uint32_t op_due;      /* раніше цієї мітки OP_TIMEOUT — застаріла */
    uint32_t wait_due;    /* те саме для CAM_WAIT */
    bool     chunk_pending;   /* CHUNK уже в черзі — другого не ставимо */
    bool     flash_fail;      /* flashing: нічого не надіслано, результат — з CHUNK */

    /* налаштування */
    uint16_t cfg_step;
    uint8_t  pid;
    uint8_t  ver;
    uint8_t  failed_reg;
    dev_status_t cfg_st;

    /* кадр */
    platform_cam_cfg_t     cam_cfg;
    platform_cam_capture_t cap;
    platform_cam_result_t  res;
    platform_cam_status_t  cap_st;
    bool     window;      /* вікно зйомки відкрите */
    bool     cap_open;    /* Platform_CameraStart() був, Platform_CameraFinish() — ще ні */
    bool     aec_ok;
    uint32_t settle_ms;   /* CAM TEST: скільки чекали сходження */

    /* Flash */
    flash_client_t flash;
    frame_io_t     io;
    uint32_t       frame_id;
    uint32_t       store_t0;   /* DWT початку запису */
    uint32_t       load_id;    /* CAM LOAD: номер кадру */

    /* CAM REG */
    uint8_t  reg;
    uint8_t  reg_val;
    bool     reg_write;   /* CAM REG <reg> <val> */
    bool     reg_wrote;   /* запис уже зроблено, тепер читання назад */
} Camera;

static Camera l_camera;
QActive * const AO_Camera = &l_camera.super;

/* Вимірювальні лічильники: пише лише Camera, читає STATS / QSTAT (виняток п. 4.1.4) */
static camera_stats_t    s_stats;
static camera_ao_stats_t s_ao;

static QEvt const l_chunk   = QEVT_INITIALIZER(CHUNK_SIG);
static QEvt const l_cmdDone = QEVT_INITIALIZER(CMD_DONE_SIG);

static QState Camera_initial(Camera * const me, void const * const par);
static QState Camera_camera(Camera * const me, QEvt const * const e);
static QState Camera_idle(Camera * const me, QEvt const * const e);
static QState Camera_busy(Camera * const me, QEvt const * const e);
static QState Camera_configuring(Camera * const me, QEvt const * const e);
static QState Camera_settling(Camera * const me, QEvt const * const e);
static QState Camera_capturing(Camera * const me, QEvt const * const e);
static QState Camera_searching(Camera * const me, QEvt const * const e);
static QState Camera_lines(Camera * const me, QEvt const * const e);
static QState Camera_flashing(Camera * const me, QEvt const * const e);
static QState Camera_flash_wait(Camera * const me, QEvt const * const e);
static QState Camera_flash_poll(Camera * const me, QEvt const * const e);
static QState Camera_reg(Camera * const me, QEvt const * const e);

void Camera_ctor(void)
{
    Camera * const me = &l_camera;

    QActive_ctor(&me->super, Q_STATE_CAST(&Camera_initial));
    QTimeEvt_ctorX(&me->lineDue, &me->super, LINE_DUE_SIG, 0U);
    QTimeEvt_ctorX(&me->opTimeout, &me->super, OP_TIMEOUT_SIG, 0U);
    QTimeEvt_ctorX(&me->wait, &me->super, CAM_WAIT_SIG, 0U);
    QTimeEvt_ctorX(&me->flashPoll, &me->super, FLASH_POLL_SIG, 0U);
    QEQueue_init(&me->deferred, me->deferredSto, 0U);   /* місткість 1 — лише frontEvt */
    BSP_traceDefer("Camera", &me->deferred);   /* I02: DEFER у QSTAT — запит тривоги, що чекає */
    FlashClient_init(&me->flash, &me->super);
    me->job = (uint8_t)JOB_NONE;
    me->tag = 0U;
    me->deferred_id = 0U;
    me->chunk_pending = false;
    me->window = false;
    s_stats = (camera_stats_t){ 0U };
    s_ao = (camera_ao_stats_t){ 0U };
}

void Camera_AoStats(camera_ao_stats_t *out)
{
    *out = s_ao;
}

void Camera_AlarmStats(camera_stats_t *out)
{
    *out = s_stats;
}

/* DIAG name=camera і name=capgate — формат ЛР3–ЛР4 (camera.h); друкує STATS */
void Camera_PrintDiag(void)
{
    capture_gate_stats_t const *g = CaptureGate_Stats();

    printf("DIAG name=camera accepted=%lu rejected=%lu stored=%lu capture_err=%lu store_err=%lu "
           "pending=%u\r\n",
           (unsigned long)s_stats.accepted, (unsigned long)s_stats.rejected,
           (unsigned long)s_stats.stored, (unsigned long)s_stats.capture_err,
           (unsigned long)s_stats.store_err, (l_camera.job == (uint8_t)JOB_ALARM) ? 1U : 0U);
    /* K04: вікно зйомки — скільки відкрито і скільки проходів відкладено; unguarded — кадри повз
     * буфер (у ЛР5 завжди 0: кадр знімає лише Camera) */
    printf("DIAG name=capgate windows=%lu deferred_logger=%lu deferred_env=%lu "
           "deferred_storage=%lu deferred_cmd=%lu unguarded=%lu late_lines=%lu\r\n",
           (unsigned long)g->windows, (unsigned long)g->deferred[CAPG_LOGGER],
           (unsigned long)g->deferred[CAPG_ENV], (unsigned long)g->deferred[CAPG_STORAGE],
           (unsigned long)g->deferred[CAPG_CMD], 0UL,
           (unsigned long)g->late_lines);
}

/* ---- допоміжне ------------------------------------------------------------------- */

static uint32_t ms_ticks_min(uint32_t ms)
{
    return MS(ms) + 1U;   /* QTimeEvt спрацьовує через N−1…N тіків: «не раніше ніж» */
}

/* Рядок CAM,… до Console; не прийнято (пул / черга Console) — лише лічильник, як у решти AO */
#define say(...)  do { if (!AoLog(__VA_ARGS__)) { s_ao.log_lost++; } } while (0)

static void cmd_done(Camera * const me)
{
    (void)me;
    Evt_Log("uart_cmd_tx");   /* пара до uart_cmd_rx — як навколо Cmd_Execute() у cmd.c ЛР4 */
    QACTIVE_POST(AO_Console, &l_cmdDone, NULL);
}

static void capture_done(Camera * const me, uint32_t frame_id, sl_cam_status_t status)
{
    CaptureDoneEvt *d = Q_NEW(CaptureDoneEvt, CAPTURE_DONE_SIG);

    d->event_id = me->alarm_id;
    d->frame_id = frame_id;
    d->status = (uint8_t)status;
    QACTIVE_POST(AO_Lock, &d->super, NULL);
}

static void reject(Camera * const me, uint32_t alarm_id)
{
    CaptureDoneEvt *d = Q_NEW(CaptureDoneEvt, CAPTURE_DONE_SIG);

    (void)me;
    s_stats.rejected++;
    d->event_id = alarm_id;
    d->frame_id = 0U;
    d->status = (uint8_t)SL_CAM_ERR_REJECTED;
    QACTIVE_POST(AO_Lock, &d->super, NULL);
}

/* Часові події з перевіркою застарілості: мітка — половина інтервалу, тож справжня подія (не раніше
 * ніж через ms) завжди її проходить, а стара, що вже стояла в черзі до нового взведення, — ні */
static void op_arm(Camera * const me, uint32_t ms)
{
    (void)QTimeEvt_disarm(&me->opTimeout);
    me->op_due = Platform_Millis() + (ms / 2U);
    QTimeEvt_armX(&me->opTimeout, ms_ticks_min(ms), 0U);
}

static bool op_fired(Camera const * const me)
{
    return (int32_t)(Platform_Millis() - me->op_due) >= 0;
}

static void wait_arm(Camera * const me, uint32_t ms)
{
    (void)QTimeEvt_disarm(&me->wait);
    me->wait_due = Platform_Millis() + (ms / 2U);
    QTimeEvt_armX(&me->wait, ms_ticks_min(ms), 0U);
}

static bool wait_fired(Camera const * const me)
{
    return (int32_t)(Platform_Millis() - me->wait_due) >= 0;
}

/* Наступний крок кадру: один CHUNK у черзі, не більше */
static void post_chunk(Camera * const me)
{
    if (!me->chunk_pending)
    {
        me->chunk_pending = true;
        QACTIVE_POST(&me->super, &l_chunk, NULL);
    }
}

/* Відкладений запит тривоги (не більше одного): скасувати, якщо це alarm_id */
static void drop_deferred(Camera * const me, uint32_t alarm_id)
{
    QEvt const * const d = me->deferred.frontEvt.e;

    if ((d != (QEvt *)0) && (((CaptureReqEvt const *)d)->alarm_id == alarm_id))
    {
        s_ao.cancelled++;
        (void)QActive_flushDeferred(&me->super, &me->deferred, 1U);
    }
}

/* Відкласти запит тривоги до кінця команди / експорту */
static void defer_alarm(Camera * const me, QEvt const * const e)
{
    uint32_t const id = Q_EVT_CAST(CaptureReqEvt)->alarm_id;

    if (id != me->deferred_id)
    {
        me->deferred_id = id;
        s_stats.deferred++;
    }
    (void)QActive_defer(&me->super, &me->deferred, e);
}

static void sccb_read(Camera * const me, uint8_t reg)
{
    me->tag++;
    I2cBus_postSccbRead(&me->super, me->tag, OV7670_I2C_ADDR, reg);
}

static void sccb_write(Camera * const me, uint8_t reg, uint8_t val)
{
    uint8_t const data[2] = { reg, val };

    me->tag++;
    I2cBus_postWrite(&me->super, me->tag, OV7670_I2C_ADDR, data, 2U);
}

/* Кадр закінчено (або перервано): вікно закрити, буфер описати, лічильники */
static void capture_finish(Camera * const me)
{
    size_t   cap;
    uint8_t *buf = CamTest_Buffer(&cap);

    (void)QTimeEvt_disarm(&me->lineDue);
    if (!me->cap_open)
    {
        return;
    }
    me->cap_open = false;
    me->cap_st = Platform_CameraFinish(&me->cap, &me->res);
    if (me->window)
    {
        me->window = false;
        CaptureGate_End();   /* BSP: догнати тіки, повернути пріоритет, CAPTURE_WIN_CLOSE */
    }
#if CAMERA_RGB565_SWAP
    ov7670_rgb565_swap_bytes(buf, me->res.bytes);   /* датчик: молодший байт першим */
#endif
    (void)cap;
    Evt_Log("capture_done");
    CaptureGate_NoteLateLines(me->res.late_lines);
    CamTest_SetFrame(me->res.bytes, me->res.width, me->res.height, me->cam_cfg.skip != 0U, 0U);
    if (me->cap_st == PLATFORM_CAM_OK)
    {
        Perf_StatAdd(CamTest_CaptureStat(), me->res.cycles);
    }
}

static char const *skip_tag(Camera const * const me)
{
    return (me->cam_cfg.skip != 0U) ? ",skip=2" : "";
}

/* Рядок CAM,photo ЛР3–ЛР4 */
static void say_photo(Camera * const me, char const *result, uint32_t store_cyc)
{
    say("CAM,photo,event=%lu,status=%s,cap=%s,capture_us=%lu,store_us=%lu,aec=%s%s\r\n",
        (unsigned long)me->alarm_id, result, CamTest_StatusName(me->cap_st),
        (unsigned long)Perf_CyclesToUs(me->res.cycles), (unsigned long)Perf_CyclesToUs(store_cyc),
        me->aec_ok ? "ok" : "settling", skip_tag(me));
}

/* ---- машина станів ---------------------------------------------------------------- */

static QState Camera_initial(Camera * const me, void const * const par)
{
    Q_UNUSED_PAR(par);
    me->job = (uint8_t)JOB_NONE;   /* OV7670 налаштовується одразу: AEC / AWB сходяться до першої тривоги */
    return Q_TRAN(&Camera_configuring);
}

/* Суперстан: запізнілі відповіді власників і часові події поза своїм станом — ігноруються */
static QState Camera_camera(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case BUS_DONE_SIG:
        case FLASH_DONE_SIG:
        case FLASH_POLL_SIG:
        case CHUNK_SIG:
        {
            me->chunk_pending = false;   /* запізнілий крок — уже нічого робити */
            return Q_HANDLED();
        }
        case LINE_DUE_SIG:
        case OP_TIMEOUT_SIG:
        case CAM_WAIT_SIG:
        {
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&QHsm_top);
}

/* ---- idle: команди і запити тривоги ----------------------------------------------- */

static QState start_alarm(Camera * const me, uint32_t alarm_id)
{
    me->job = (uint8_t)JOB_ALARM;
    me->alarm_id = alarm_id;
    s_stats.accepted++;
    return CamTest_Ready() ? Q_TRAN(&Camera_capturing) : Q_TRAN(&Camera_configuring);
}

static bool parse_hex(char const *s, char const **end, uint8_t *out)
{
    char         *e = NULL;
    unsigned long v = strtoul(s, &e, 16);

    if ((e == s) || (v > 0xFFUL))
    {
        return false;
    }
    *out = (uint8_t)v;
    *end = e;
    return true;
}

/* CAM REG <hex> [<hex>]: true — аргументи правильні */
static bool parse_reg(Camera * const me, char const *arg)
{
    char const *end;

    if (!parse_hex(arg, &end, &me->reg))
    {
        return false;
    }
    while (*end == ' ')
    {
        end++;
    }
    me->reg_write = false;
    if (*end != '\0')
    {
        char const *v = end;

        if (!parse_hex(v, &end, &me->reg_val) || (*end != '\0'))
        {
            return false;
        }
        me->reg_write = true;
    }
    return true;
}

static QState idle_command(Camera * const me, char const *line)
{
    Evt_Log("uart_cmd_rx");
    s_ao.cmds++;
    if (strcmp(line, "CAM TEST") == 0)
    {
        if (FrameExport_Busy())
        {
            s_ao.cmd_busy++;
            say("CAM,busy,op=test,reason=export\r\n");
            cmd_done(me);
            return Q_HANDLED();
        }
        me->job = (uint8_t)JOB_TEST;
        return CamTest_Ready() ? Q_TRAN(&Camera_settling) : Q_TRAN(&Camera_configuring);
    }
    if (strcmp(line, "CAM PATTERN") == 0)
    {
        if (FrameExport_Busy())
        {
            s_ao.cmd_busy++;
            say("CAM,busy,op=pattern,reason=export\r\n");
        }
        else
        {
            size_t   n = CamTest_MakePattern();
            uint8_t *buf = CamTest_Buffer(NULL);

            say("CAM,pattern,bytes=%lu,crc=0x%08lX%s\r\n", (unsigned long)n,
                (unsigned long)crc32_compute(buf, n), CamTest_SkipMode() ? ",skip=2" : "");
        }
        cmd_done(me);
        return Q_HANDLED();
    }
    if (strncmp(line, "CAM LOAD ", 9U) == 0)
    {
        char         *end = NULL;
        unsigned long id = strtoul(line + 9, &end, 10);

        if (FrameExport_Busy())
        {
            s_ao.cmd_busy++;
            say("CAM,busy,op=load,reason=export\r\n");
            cmd_done(me);
            return Q_HANDLED();
        }
        me->load_id = (uint32_t)id;
        if ((end == (line + 9)) || (*end != '\0') || !Frames_Ready())
        {
            dev_status_t st = ((end == (line + 9)) || (*end != '\0')) ? DEV_ERR_PARAM : DEV_ERR_STATE;

            CamTest_SetFrame(0U, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT, false, 0U);
            say("CAM,load,frame=%lu,status=%s,event=0,w=0,h=0,len=0,crc=0x%08lX\r\n", id,
                CamTest_LoadName(st), (unsigned long)crc32_compute(CamTest_Buffer(NULL), 0U));
            cmd_done(me);
            return Q_HANDLED();
        }
        me->job = (uint8_t)JOB_LOAD;
        return Q_TRAN(&Camera_flashing);
    }
    if (strncmp(line, "CAM REG ", 8U) == 0)
    {
        if (!parse_reg(me, line + 8))
        {
            say("CAM,reg,status=param\r\n");
            cmd_done(me);
            return Q_HANDLED();
        }
        me->job = (uint8_t)JOB_REG;
        return CamTest_Ready() ? Q_TRAN(&Camera_reg) : Q_TRAN(&Camera_configuring);
    }
    if ((strncmp(line, "CAM SKIP", 8U) == 0) && ((line[8] == '\0') || (line[8] == ' ')))
    {
        char const *arg = line + 8;

        while (*arg == ' ')
        {
            arg++;
        }
        if ((*arg == '\0') || (strcmp(arg, "0") == 0) || (strcmp(arg, "1") == 0))
        {
            if (*arg != '\0')
            {
                CamTest_SetSkipMode(*arg == '1');
            }
            say("CAM,skip,mode=%u\r\n", CamTest_SkipMode() ? 1U : 0U);
        }
        else
        {
            say("CAM,skip,status=param\r\n");
        }
        cmd_done(me);
        return Q_HANDLED();
    }
    if (strcmp(line, "CAM EXPORT") == 0)
    {
        size_t         bytes;
        uint16_t       w;
        uint16_t       h;
        uint8_t        fmt;
        const uint8_t *px = CamTest_Frame(&bytes);

        CamTest_FrameGeometry(&w, &h, &fmt);
        if ((bytes == 0U) || (bytes != ((size_t)w * h * CAMERA_BPP)))
        {
            say("CAM,export,status=no_frame\r\n");
        }
        else
        {
            char head[96];

            if (!FrameExport_Begin(px, (uint32_t)bytes, CamTest_FrameEvent(), w, h,
                                   fmt == (uint8_t)FRAME_FORMAT_RGB565_SKIP2, head, sizeof(head)))
            {
                s_ao.cmd_busy++;
                say("CAM,busy,op=export,reason=export\r\n");
            }
            else
            {
                say("%s\r\n", head);   /* далі рядки кадру бере Console фоном (FrameExport_NextLine) */
            }
        }
        cmd_done(me);
        return Q_HANDLED();
    }
    say("ERR,cmd=unknown\r\n");
    cmd_done(me);
    return Q_HANDLED();
}

static QState Camera_idle(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            me->job = (uint8_t)JOB_NONE;
            /* Запит тривоги чекав кінця команди: тепер його черга */
            (void)QActive_recall(&me->super, &me->deferred);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->wait);
            return Q_HANDLED();
        }
        case CAPTURE_REQ_SIG:
        {
            CaptureReqEvt const * const r = Q_EVT_CAST(CaptureReqEvt);

            if (r->alarm_id == 0U)
            {
                reject(me, r->alarm_id);
                return Q_HANDLED();
            }
            if (FrameExport_Busy())
            {
                /* Буфер віддано експорту на ПК: кадр тривоги не відкидаємо (ЛР4) — чекаємо */
                if (!QEQueue_isEmpty(&me->deferred))
                {
                    reject(me, r->alarm_id);
                    return Q_HANDLED();
                }
                defer_alarm(me, e);
                wait_arm(me, TBD_CAMERA_RETRY_MS);
                return Q_HANDLED();
            }
            return start_alarm(me, r->alarm_id);
        }
        case CAM_WAIT_SIG:
        {
            if (!wait_fired(me) || QEQueue_isEmpty(&me->deferred))
            {
                return Q_HANDLED();   /* застаріла або відкладений запит уже скасовано */
            }
            if (FrameExport_Busy())
            {
                wait_arm(me, TBD_CAMERA_RETRY_MS);
            }
            else
            {
                (void)QActive_recall(&me->super, &me->deferred);
            }
            return Q_HANDLED();
        }
        case CANCEL_SIG:
        {
            drop_deferred(me, Q_EVT_CAST(CaptureReqEvt)->alarm_id);
            return Q_HANDLED();
        }
        case CAM_CMD_SIG:
        {
            return idle_command(me, Q_EVT_CAST(LineEvt)->text);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_camera);
}

/* ---- busy: суперстан усіх операцій ------------------------------------------------- */

static char const *cmd_op(char const *line)
{
    if (strcmp(line, "CAM TEST") == 0)        { return "test"; }
    if (strcmp(line, "CAM PATTERN") == 0)     { return "pattern"; }
    if (strncmp(line, "CAM LOAD", 8U) == 0)   { return "load"; }
    if (strncmp(line, "CAM REG", 7U) == 0)    { return "reg"; }
    if (strncmp(line, "CAM SKIP", 8U) == 0)   { return "skip"; }
    if (strcmp(line, "CAM EXPORT") == 0)      { return "export"; }
    return "cam";
}

static QState Camera_busy(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->opTimeout);
            return Q_HANDLED();
        }
        case CAM_CMD_SIG:
        {
            /* Буфер, DVP і SCCB зайняті: як ЛР4, CAM,busy,…,reason=capture */
            Evt_Log("uart_cmd_rx");
            s_ao.cmds++;
            s_ao.cmd_busy++;
            say("CAM,busy,op=%s,reason=capture\r\n", cmd_op(Q_EVT_CAST(LineEvt)->text));
            cmd_done(me);
            return Q_HANDLED();
        }
        case CAPTURE_REQ_SIG:
        {
            CaptureReqEvt const * const r = Q_EVT_CAST(CaptureReqEvt);

            /* Камера зайнята командою CAM …: кадр тривоги чекає (ЛР4: «не відкидаємо»). Кадр
             * попередньої тривоги ще йде або один уже чекає — камера одна, REJECTED */
            if ((me->job == (uint8_t)JOB_ALARM) || (r->alarm_id == 0U) ||
                !QEQueue_isEmpty(&me->deferred))
            {
                reject(me, r->alarm_id);
                return Q_HANDLED();
            }
            defer_alarm(me, e);
            return Q_HANDLED();
        }
        case CANCEL_SIG:
        {
            CaptureReqEvt const * const r = Q_EVT_CAST(CaptureReqEvt);

            if ((me->job == (uint8_t)JOB_ALARM) && (r->alarm_id == me->alarm_id))
            {
                /* Lock уже записав PHOTO_ERR TIMEOUT: кадр без посилання нікому не потрібен */
                s_ao.cancelled++;
                if (QP_SCN_CAMERA_ONE_STEP != 0)
                {
                    Evt_Log("cam_stopped");   /* лише збірка 33 A: пара cam_cancel → cam_stopped */
                }
                return Q_TRAN(&Camera_idle);
            }
            drop_deferred(me, r->alarm_id);
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_camera);
}

/* ---- configuring: OV7670 по SCCB через I2cBus -------------------------------------- */

static void cfg_send(Camera * const me)
{
    size_t              n;
    const ov7670_reg_t *table = ov7670_qqvga_rgb565_table(&n);

    switch (me->cfg_step)
    {
        case CFG_PID:
        {
            sccb_read(me, OV7670_REG_PID);
            break;
        }
        case CFG_VER:
        {
            sccb_read(me, OV7670_REG_VER);
            break;
        }
        case CFG_RESET:
        {
            sccb_write(me, OV7670_REG_COM7, OV7670_COM7_RESET);
            break;
        }
        case CFG_CLKRC:
        {
            sccb_write(me, OV7670_REG_CLKRC, (uint8_t)(TBD_CAMERA_CLKRC & OV7670_CLKRC_MASK));
            break;
        }
        default:
        {
            ov7670_reg_t const *r = &table[me->cfg_step - CFG_TABLE];

            sccb_write(me, r->reg, r->val);
            break;
        }
    }
}

static uint8_t cfg_reg(Camera const * const me)
{
    size_t              n;
    const ov7670_reg_t *table = ov7670_qqvga_rgb565_table(&n);

    switch (me->cfg_step)
    {
        case CFG_PID:   return OV7670_REG_PID;
        case CFG_VER:   return OV7670_REG_VER;
        case CFG_RESET: return OV7670_REG_COM7;
        case CFG_CLKRC: return OV7670_REG_CLKRC;
        default:        return table[me->cfg_step - CFG_TABLE].reg;
    }
}

/* Налаштування закінчено (st) — рядок CAM,init і далі за завданням */
static QState cfg_end(Camera * const me, dev_status_t st)
{
    me->cfg_st = st;
    say("CAM,init,status=%s,pid=0x%02X,ver=0x%02X,clkrc=0x%02X,failed_reg=0x%02X\r\n",
        CamTest_DevName(st), (unsigned)me->pid, (unsigned)me->ver,
        (unsigned)(TBD_CAMERA_CLKRC & OV7670_CLKRC_MASK), (unsigned)me->failed_reg);
    CamTest_SetReady(st == DEV_OK, Platform_Millis());
    if (st != DEV_OK)
    {
        s_ao.sccb_err++;
    }
    switch (me->job)
    {
        case JOB_ALARM:
        {
            if (st == DEV_OK)
            {
                return Q_TRAN(&Camera_capturing);
            }
            s_stats.capture_err++;
            me->cap_st = PLATFORM_CAM_ERR_ARG;
            me->res = (platform_cam_result_t){ 0U };
            me->aec_ok = false;
            say_photo(me, "capture_err", 0U);
            capture_done(me, 0U, SL_CAM_ERR_CAPTURE);
            return Q_TRAN(&Camera_idle);
        }
        case JOB_TEST:
        {
            if (st == DEV_OK)
            {
                return Q_TRAN(&Camera_settling);
            }
            cmd_done(me);   /* причина — у CAM,init */
            return Q_TRAN(&Camera_idle);
        }
        case JOB_REG:
        {
            if (st == DEV_OK)
            {
                return Q_TRAN(&Camera_reg);
            }
            cmd_done(me);
            return Q_TRAN(&Camera_idle);
        }
        default:
        {
            return Q_TRAN(&Camera_idle);
        }
    }
}

static QState Camera_configuring(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            me->cfg_step = CFG_PID;
            me->pid = 0U;
            me->ver = 0U;
            me->failed_reg = 0U;
            CamTest_SetReady(false, Platform_Millis());
            op_arm(me, TBD_CAMERA_SCCB_TIMEOUT_MS);
            cfg_send(me);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->wait);
            return Q_HANDLED();
        }
        case BUS_DONE_SIG:
        {
            BusDoneEvt const * const d = Q_EVT_CAST(BusDoneEvt);
            size_t                   n;

            if (d->tag != me->tag)
            {
                return Q_HANDLED();   /* відповідь на старий запит (після тайм-ауту) */
            }
            (void)ov7670_qqvga_rgb565_table(&n);
            if (d->st != DEV_OK)
            {
                /* ov7670_init: збій читання PID / VER — без failed_reg; запису — регістр зупинки */
                me->failed_reg = (me->cfg_step >= (uint16_t)CFG_RESET) ? cfg_reg(me) : 0U;
                return cfg_end(me, d->st);
            }
            if (me->cfg_step == (uint16_t)CFG_PID)
            {
                me->pid = d->data[0];
            }
            else if (me->cfg_step == (uint16_t)CFG_VER)
            {
                me->ver = d->data[0];
                if ((me->pid != OV7670_PID_VALUE) || (me->ver != OV7670_VER_VALUE))
                {
                    return cfg_end(me, DEV_ERR_ID);
                }
            }
            else if (me->cfg_step == (uint16_t)CFG_RESET)
            {
                /* Пауза після скидання — часова подія, а не Platform_DelayMs */
                me->cfg_step++;
                wait_arm(me, OV7670_RESET_DELAY_MS);
                return Q_HANDLED();
            }
            else
            {
                /* CLKRC або рядок таблиці записано */
            }
            me->cfg_step++;
            if (me->cfg_step >= (uint16_t)(CFG_TABLE + n))
            {
                return cfg_end(me, DEV_OK);
            }
            cfg_send(me);
            return Q_HANDLED();
        }
        case CAM_WAIT_SIG:
        {
            if (wait_fired(me) && (me->cfg_step == (uint16_t)CFG_CLKRC))
            {
                cfg_send(me);   /* CLKRC після паузи */
            }
            return Q_HANDLED();
        }
        case OP_TIMEOUT_SIG:
        {
            if (!op_fired(me))
            {
                return Q_HANDLED();
            }
            me->failed_reg = cfg_reg(me);
            return cfg_end(me, DEV_ERR_TIMEOUT);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_busy);
}

/* ---- settling: CAM TEST чекає сходження AEC / AWB ---------------------------------- */

static QState Camera_settling(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            me->settle_ms = CamTest_SettleLeftMs(Platform_Millis());
            wait_arm(me, (me->settle_ms != 0U) ? me->settle_ms : 1U);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->wait);
            return Q_HANDLED();
        }
        case CAM_WAIT_SIG:
        {
            if (!wait_fired(me))
            {
                return Q_HANDLED();
            }
            return Q_TRAN(&Camera_capturing);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_busy);
}

/* ---- capturing: кадр по кроках ---------------------------------------------------- */

static QState capture_result(Camera * const me);

static QState Camera_capturing(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            size_t cap;

            CamTest_CaptureConfig(&me->cam_cfg);
            me->aec_ok = CamTest_AecSettled();
            me->window = false;
            Evt_Log("capture_start");
            (void)Platform_CameraStart(&me->cap, &me->cam_cfg, CamTest_Buffer(&cap), cap);
            me->cap_open = true;
            op_arm(me, TBD_CAMERA_OP_TIMEOUT_MS);
            return Q_HANDLED();
        }
        case Q_INIT_SIG:
        {
            return Q_TRAN(&Camera_searching);
        }
        case Q_EXIT_SIG:
        {
            capture_finish(me);   /* CANCEL посеред кадру: вікно закрити обов'язково (інакше — уже) */
            (void)QTimeEvt_disarm(&me->lineDue);
            (void)QTimeEvt_disarm(&me->opTimeout);
            return Q_HANDLED();
        }
        case OP_TIMEOUT_SIG:
        {
            if (!op_fired(me))
            {
                return Q_HANDLED();
            }
            capture_finish(me);
            if (me->cap_st == PLATFORM_CAM_OK)
            {
                me->cap_st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
            }
            return capture_result(me);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_busy);
}

static QState Camera_searching(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            post_chunk(me);
            return Q_HANDLED();
        }
        case CHUNK_SIG:
        {
            uint32_t const t0 = Platform_Cycles();
            uint32_t const slice = Platform_CpuHz() / 1000000U * TBD_CAMERA_SEARCH_SLICE_US;
            int found;

            me->chunk_pending = false;
            s_ao.search_steps++;
            /* Опитування VSYNC порцією, далі CHUNK собі: між порціями працює кожен, хто готовий */
            do
            {
                found = Platform_CameraSearch(&me->cap);
            } while ((found == 0) && ((uint32_t)(Platform_Cycles() - t0) < slice));
            if (found == 0)
            {
                post_chunk(me);
                return Q_HANDLED();
            }
            if (found < 0)
            {
                capture_finish(me);
                return capture_result(me);
            }
            if (QP_SCN_CAMERA_ONE_STEP != 0)
            {
                /* Лише збірка 33 A: увесь кадр (≈ 1 с) в одному обробнику, без вікна зйомки. CANCEL від
                 * Lock чекає в черзі до кінця кроку — це й вимірюється */
                uint32_t next_us = 0U;

                PROBE_ON(PLATFORM_PROBE_CAMERA);
                while (Platform_CameraMoreLines(&me->cap) &&
                       (Platform_CameraLine(&me->cap, &next_us) != PLATFORM_CAM_LINE_ERR))
                {
                    s_ao.line_steps++;
                }
                PROBE_OFF(PLATFORM_PROBE_CAMERA);
                capture_finish(me);
                return capture_result(me);
            }
            /* Кадр почався: вікно зйомки (BSP: пріоритет 10, CAPTURE_WIN_OPEN), одразу перша лінія */
            me->window = true;
            CaptureGate_Begin();
            return Q_TRAN(&Camera_lines);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_capturing);
}

static QState Camera_lines(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            post_chunk(me);
            return Q_HANDLED();
        }
        case CHUNK_SIG:
        case LINE_DUE_SIG:
        {
            uint32_t next_us = 0U;
            uint32_t const t0 = Platform_Cycles();
            uint32_t dt;

            if (e->sig == CHUNK_SIG)
            {
                me->chunk_pending = false;
            }
            /* Один крок — одна лінія: HREF, 320 Б під PRIMASK (≈ 1,7 мс), спад HREF */
            (void)Platform_CameraLine(&me->cap, &next_us);
            dt = Platform_Cycles() - t0;
            s_ao.line_steps++;
            if (dt > s_ao.line_max_cyc)
            {
                s_ao.line_max_cyc = dt;
            }
            CaptureGate_LineDone();   /* BSP: догнати тіки ОС і HAL, втрачені під маскою */
            if (!Platform_CameraMoreLines(&me->cap))
            {
                capture_finish(me);
                return capture_result(me);
            }
            {
                uint32_t const tick_us = 1000000U / AO_TICKS_PER_SEC;

                /* LINE_DUE на n тіків, n × тік ≤ до лінії − запас: часова подія приходить через
                 * (n − 1 … n] тіків, тож камера прокидається не пізніше ніж за запас до HREF */
                if (next_us > (TBD_CAMERA_WAKE_MARGIN_US + tick_us))
                {
                    s_ao.line_due++;
                    QTimeEvt_armX(&me->lineDue, (next_us - TBD_CAMERA_WAKE_MARGIN_US) / tick_us, 0U);
                }
                else
                {
                    s_ao.line_chunk++;
                    post_chunk(me);
                }
            }
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_capturing);
}

/* Кадр знято (або ні): куди далі */
static QState capture_result(Camera * const me)
{
    if (me->job == (uint8_t)JOB_TEST)
    {
        size_t         bytes;
        const uint8_t *px = CamTest_Frame(&bytes);

        say("CAM,result,status=%s,bytes=%lu,lines=%u,short=%u,vglitch=%u,capture_us=%lu,"
            "crc=0x%08lX,settle_ms=%lu%s\r\n",
            CamTest_StatusName(me->cap_st), (unsigned long)me->res.bytes, (unsigned)me->res.lines,
            (unsigned)me->res.short_lines, (unsigned)me->res.vsync_glitches,
            (unsigned long)Perf_CyclesToUs(me->res.cycles), (unsigned long)crc32_compute(px, bytes),
            (unsigned long)me->settle_ms, skip_tag(me));
        cmd_done(me);
        return Q_TRAN(&Camera_idle);
    }
    if (me->cap_st != PLATFORM_CAM_OK)
    {
        s_stats.capture_err++;
        say_photo(me, "capture_err", 0U);
        capture_done(me, 0U, SL_CAM_ERR_CAPTURE);
        return Q_TRAN(&Camera_idle);
    }
    CamTest_SetFrame(me->res.bytes, me->res.width, me->res.height, me->cam_cfg.skip != 0U, me->alarm_id);
    return Q_TRAN(&Camera_flashing);
}

/* ---- flashing: запис кадру тривоги або CAM LOAD через AO Flash --------------------- */

static QState flash_end(Camera * const me, dev_status_t st);

static QState Camera_flashing(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            dev_status_t st = DEV_OK;
            size_t       cap;
            uint8_t     *buf = CamTest_Buffer(&cap);

            op_arm(me, TBD_CAMERA_OP_TIMEOUT_MS);
            me->flash_fail = false;
            if (me->job == (uint8_t)JOB_ALARM)
            {
                frame_header_t h;
                uint16_t       w;
                uint16_t       hh;
                uint8_t        fmt;
                size_t         bytes;

                (void)CamTest_Frame(&bytes);
                CamTest_FrameGeometry(&w, &hh, &fmt);
                memset(&h, 0, sizeof(h));
                h.format = fmt;
                h.width = w;
                h.height = hh;
                h.event_seq = me->alarm_id;   /* той самий seq, що в журналі */
                h.data_len = (uint32_t)bytes;
                me->frame_id = Frames_Store()->next_id;
                Evt_Log("flash_wr_start");
                me->store_t0 = Platform_Cycles();
                if (!Frames_Ready())
                {
                    st = DEV_ERR_STATE;   /* Flash немає (FRM,MOUNT,err) */
                }
                else
                {
                    FrameIo_save(&me->io, &h, me->frame_id, buf);
                }
            }
            else
            {
                FrameIo_load(&me->io, me->load_id, buf, cap);
            }
            if ((st != DEV_OK) || !FrameIo_next(&me->io, &me->flash, DEV_OK, &st))
            {
                /* Нічого не надіслано (параметри): одразу результат, з наступного кроку */
                me->cfg_st = st;
                me->flash_fail = true;
                post_chunk(me);
            }
            return Q_HANDLED();
        }
        case Q_INIT_SIG:
        {
            return Q_TRAN(&Camera_flash_wait);
        }
        case CHUNK_SIG:
        {
            me->chunk_pending = false;
            if (!me->flash_fail)
            {
                return Q_HANDLED();   /* застарілий */
            }
            return flash_end(me, me->cfg_st);
        }
        case OP_TIMEOUT_SIG:
        {
            if (!op_fired(me))
            {
                return Q_HANDLED();
            }
            return flash_end(me, DEV_ERR_TIMEOUT);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_busy);
}

static QState Camera_flash_wait(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case FLASH_DONE_SIG:
        {
            dev_status_t st = DEV_OK;

            switch (FlashClient_done(&me->flash, Q_EVT_CAST(FlashDoneEvt), &st))
            {
                case FLASH_RES_BUSY:
                {
                    return Q_TRAN(&Camera_flash_poll);
                }
                case FLASH_RES_DONE:
                {
                    if (FrameIo_next(&me->io, &me->flash, st, &st))
                    {
                        return Q_HANDLED();   /* наступна сторінка / стирання */
                    }
                    return flash_end(me, st);
                }
                default:
                {
                    return Q_HANDLED();   /* не на цей запит */
                }
            }
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_flashing);
}

static QState Camera_flash_poll(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            QTimeEvt_armX(&me->flashPoll, ms_ticks_min(TBD_FLASH_POLL_MS), 0U);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->flashPoll);
            return Q_HANDLED();
        }
        case FLASH_POLL_SIG:
        {
            FlashClient_retry(&me->flash);
            return Q_TRAN(&Camera_flash_wait);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_flashing);
}

static QState flash_end(Camera * const me, dev_status_t st)
{
    if (me->job == (uint8_t)JOB_ALARM)
    {
        uint32_t const store_cyc = Platform_Cycles() - me->store_t0;

        Evt_Log("flash_wr_done");
        if (st == DEV_OK)
        {
            frame_store_t * const fs = Frames_Store();

            fs->next_id = me->frame_id + 1U;   /* як frame_store_write() після успіху */
            Perf_StatAdd(CamTest_StoreStat(), store_cyc);
            s_stats.stored++;
            say_photo(me, "ok", store_cyc);
            capture_done(me, me->frame_id, SL_CAM_OK);
        }
        else
        {
            s_stats.store_err++;
            say_photo(me, "store_err", store_cyc);
            capture_done(me, 0U, SL_CAM_ERR_STORE);
        }
        return Q_TRAN(&Camera_idle);
    }

    /* CAM LOAD */
    {
        frame_header_t const *h = &me->io.hdr;
        bool const flash_err = (strcmp(CamTest_LoadName(st), "flash_err") == 0);

        if (st == DEV_OK)
        {
            CamTest_SetFrame(h->data_len, h->width, h->height, h->format == (uint8_t)FRAME_FORMAT_RGB565_SKIP2,
                             h->event_seq);
        }
        else
        {
            CamTest_SetFrame(0U, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT, false, 0U);
        }
        {
            size_t         bytes;
            const uint8_t *px = CamTest_Frame(&bytes);

            say("CAM,load,frame=%lu,status=%s,event=%lu,w=%u,h=%u,len=%lu,crc=0x%08lX%s%s\r\n",
                (unsigned long)me->load_id, CamTest_LoadName(st),
                (unsigned long)((st == DEV_OK) ? h->event_seq : 0U), (unsigned)((st == DEV_OK) ? h->width : 0U),
                (unsigned)((st == DEV_OK) ? h->height : 0U), (unsigned long)bytes,
                (unsigned long)crc32_compute(px, bytes), flash_err ? ",err=" : "",
                flash_err ? CamTest_LoadErrName(st) : "");
        }
        cmd_done(me);
        return Q_TRAN(&Camera_idle);
    }
}

/* ---- reg: CAM REG через I2cBus ----------------------------------------------------- */

static QState Camera_reg(Camera * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            op_arm(me, TBD_CAMERA_SCCB_TIMEOUT_MS);
            me->reg_wrote = false;
            if (me->reg_write)
            {
                sccb_write(me, me->reg, me->reg_val);
            }
            else
            {
                sccb_read(me, me->reg);
            }
            return Q_HANDLED();
        }
        case BUS_DONE_SIG:
        {
            BusDoneEvt const * const d = Q_EVT_CAST(BusDoneEvt);

            if (d->tag != me->tag)
            {
                return Q_HANDLED();
            }
            if ((d->st == DEV_OK) && me->reg_write && !me->reg_wrote)
            {
                me->reg_wrote = true;   /* записано — прочитати назад, як ЛР3 */
                sccb_read(me, me->reg);
                return Q_HANDLED();
            }
            say("CAM,reg,op=%s,reg=0x%02X,val=0x%02X,status=%s\r\n", me->reg_write ? "write" : "read",
                (unsigned)me->reg, (d->st == DEV_OK) ? (unsigned)d->data[0] : 0U,
                CamTest_DevName(d->st));
            cmd_done(me);
            return Q_TRAN(&Camera_idle);
        }
        case OP_TIMEOUT_SIG:
        {
            if (!op_fired(me))
            {
                return Q_HANDLED();
            }
            say("CAM,reg,op=%s,reg=0x%02X,val=0x00,status=%s\r\n", me->reg_write ? "write" : "read",
                (unsigned)me->reg, CamTest_DevName(DEV_ERR_TIMEOUT));
            cmd_done(me);
            return Q_TRAN(&Camera_idle);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Camera_busy);
}
