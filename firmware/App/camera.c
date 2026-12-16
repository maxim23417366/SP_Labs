/**
  ******************************************************************************
  * @file    camera.c
  * @brief   ЛР3 (I09): запит кадру від FSM → захоплення → запис у W25Q64 з ID події.
  *          Сильна SmartLock_CameraRequest() замінює слабку заглушку sl_camera_link.c.
  ******************************************************************************
  */
#include "camera.h"

#include <stdio.h>

#include "app_config.h"
#include "app_os.h"
#include "cam_test.h"
#include "capture_gate.h"
#include "evt.h"
#include "frame_store.h"
#include "sl_camera_frames.h"
#include "sl_camera_link.h"
#include "smartlock_hooks.h"

static uint32_t       s_req;                 /* ID події, для якої чекає кадр; 0 — немає */
static bool           s_defer_counted;       /* K04 (Д3): відкладення цього запиту вже пораховано */
static camera_stats_t s_stats;

void Camera_Init(void)
{
    s_req = 0U;
    s_defer_counted = false;
    s_stats = (camera_stats_t){ 0U };
}

bool SmartLock_CameraRequest(uint32_t event_id)
{
    bool ok;

    /* ЛР4: fsm (пр. 4) витісняє camera (пр. 1) і читає/пише s_req та лічильники — одна секція */
    App_CriticalEnter();
    ok = (event_id != 0U) && (s_req == 0U) && !CamTest_FrameLocked();
    if (ok)
    {
        s_req = event_id;
        s_defer_counted = false;
        s_stats.accepted++;
    }
    else
    {
        s_stats.rejected++;
    }
    App_CriticalExit();
    if (ok)
    {
        /* K04: сповіщення з ID тривоги будить задачу camera (пр. 1) одразу, без опитування.
         * Поза секцією: це виклик ядра. Слот s_req — єдине джерело правди, сповіщення лише
         * будить. */
        App_OsWakeArg(APP_TASK_CAMERA, event_id);
    }
    return ok;
}

bool Camera_Pending(void)
{
    return s_req != 0U;
}

bool SmartLock_CameraPending(void)
{
    return Camera_Pending();
}

/* Захоплення і запис кадру для запиту id; ресурс (CamTest_BusyEnter) уже зайнято */
static void process_request(uint32_t id)
{
    platform_cam_result_t r;
    platform_cam_status_t cap;
    const uint8_t *frame;
    size_t bytes = 0U;
    uint32_t t0;
    uint32_t store_cyc = 0U;
    uint16_t fw = 0U;
    uint16_t fh = 0U;
    uint8_t fmt = (uint8_t)FRAME_FORMAT_RGB565;
    const char *result;
    bool ok;
    bool aec_ok;

    PROBE_ON(PLATFORM_PROBE_CAMERA);       /* PB2: захоплення кадру */
    ok = CamTest_Capture(&cap, &r);
    PROBE_OFF(PLATFORM_PROBE_CAMERA);
    /* Без очікування сходження AEC (cam_test.c): камеру налаштовано при старті, і до
     * LOCKED минає ≥ 15 с; якщо ж її щойно (пере)ініціалізовано — кадр позначено */
    aec_ok = CamTest_AecSettled();
    if (!ok)
    {
        s_stats.capture_err++;
        SmartLock_OnCameraResult(id, 0U, SL_CAM_ERR_CAPTURE);
        result = "capture_err";
    }
    else
    {
        frame = CamTest_Frame(&bytes);
        CamTest_FrameGeometry(&fw, &fh, &fmt);   /* K04: з пропуском кадр менший, формат — окремий код */
        CamTest_SetFrameEvent(id);
        Evt_Log("flash_wr_start");
        PROBE_ON(PLATFORM_PROBE_STORAGE);  /* PB12: запис кадру у W25Q64 */
        t0 = Platform_Cycles();
        ok = (SmartLock_CameraStoreFrame(id, fmt, fw, fh, frame, (uint32_t)bytes) == DEV_OK);
        store_cyc = Platform_Cycles() - t0;
        PROBE_OFF(PLATFORM_PROBE_STORAGE);
        if (ok)
        {
            Perf_StatAdd(CamTest_StoreStat(), store_cyc);
            s_stats.stored++;
            result = "ok";
        }
        else
        {
            s_stats.store_err++;
            result = "store_err";
        }
        Evt_Log("flash_wr_done");
    }
    printf("CAM,photo,event=%lu,status=%s,cap=%s,capture_us=%lu,store_us=%lu,aec=%s%s\r\n",
           (unsigned long)id, result, CamTest_StatusName(cap),
           (unsigned long)Perf_CyclesToUs(r.cycles), (unsigned long)Perf_CyclesToUs(store_cyc),
           aec_ok ? "ok" : "settling", CamTest_SkipMode() ? ",skip=2" : "");
}

/* K04 (Д3): «відкладено» — це перехід запит → відкладений, а не кожен повтор через 10 мс, поки
 * команда або експорт тримають буфер (сотні за експорт). Лічимо один раз на запит. */
static void note_deferred(void)
{
    App_CriticalEnter();   /* прапорець скидає fsm (SmartLock_CameraRequest) у тій самій секції */
    if (!s_defer_counted)
    {
        s_defer_counted = true;
        s_stats.deferred++;
    }
    App_CriticalExit();
}

bool SmartLock_CameraPoll(uint32_t now_ms)
{
    uint32_t id = s_req;

    (void)now_ms;
    if (id == 0U)
    {
        return false;
    }
    /* ЛР4 (C2): буфер кадру, DVP і SCCB — один ресурс з командами CAM … (задача cmd, пр. 3,
     * витісняє цю, пр. 1). Зайнято командою або експортом кадру — кадр тривоги НЕ відкидаємо:
     * запит лишається в s_req; задачу будить кінець команди / експорту (CamTest_BusyExit,
     * FrameExport) або повтор через TBD_CAMERA_RETRY_MS (AppTasks_CameraWaitMs). */
    if (!CamTest_BusyEnter())
    {
        note_deferred();
        return false;
    }
    if (CamTest_FrameLocked())
    {
        /* K04 (С2): віддати ресурс БЕЗ пробудження — CamTest_BusyExit() будить camera, поки є
         * запит, і задача крутилась би сама собою без блокування весь експорт (≈ 8 с, idle і
         * STATS «брешуть»). Далі — повтор через TBD_CAMERA_RETRY_MS і пробудження з кінця експорту. */
        CamTest_BusyRelease();
        note_deferred();
        return false;
    }
    App_CriticalEnter();
    s_req = 0U;
    App_CriticalExit();

    process_request(id);
    CamTest_BusyExit();
    return true;
}

const camera_stats_t *Camera_Stats(void)
{
    return &s_stats;
}

__attribute__((weak)) bool SmartLock_CameraAoDiag(camera_stats_t *out, bool *pending)
{
    (void)out;
    (void)pending;
    return false;
}

void Camera_PrintDiag(void)
{
    const capture_gate_stats_t *g = CaptureGate_Stats();
    camera_stats_t st = s_stats;
    bool pending = Camera_Pending();

    (void)SmartLock_CameraAoDiag(&st, &pending);
    printf("DIAG name=camera accepted=%lu rejected=%lu stored=%lu capture_err=%lu store_err=%lu "
           "pending=%u\r\n",
           (unsigned long)st.accepted, (unsigned long)st.rejected,
           (unsigned long)st.stored, (unsigned long)st.capture_err,
           (unsigned long)st.store_err, pending ? 1U : 0U);
    /* K04: вікно зйомки — скільки відкрито і скільки проходів відкладено (критерії rtos-design.md
     * §4.1); unguarded — виклики CamTest_Capture без BusyEnter (мусить бути 0) */
    printf("DIAG name=capgate windows=%lu deferred_logger=%lu deferred_env=%lu "
           "deferred_storage=%lu deferred_cmd=%lu unguarded=%lu late_lines=%lu\r\n",
           (unsigned long)g->windows, (unsigned long)g->deferred[CAPG_LOGGER],
           (unsigned long)g->deferred[CAPG_ENV], (unsigned long)g->deferred[CAPG_STORAGE],
           (unsigned long)g->deferred[CAPG_CMD], (unsigned long)CamTest_UnguardedCaptures(),
           (unsigned long)g->late_lines);
}
