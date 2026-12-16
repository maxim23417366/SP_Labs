/**
  ******************************************************************************
  * @file    app_tasks.c
  * @brief   Тіла runtime-задач, проходи для задач ОС і реєстрація в таблиці.
  *
  *          Задачі тут — тонкі: виклик точки підключення з smartlock_hooks.h,
  *          яку реалізує власник картки. Тому додати нову задачу = один рядок
  *          Sched_Add().
  *
  *          ЛР4 (K03): кожна задача має публічний прохід AppTasks_<Ім'я>Pass()
  *          (app_tasks.h). Його викликає цикл задачі FreeRTOS (Core/Src/app_rtos.c)
  *          або Super Loop через Sched_RunOnce(); статистика STATS однакова.
  ******************************************************************************
  */
#include "app_tasks.h"

#include "app.h"
#include "app_config.h"
#include "app_os.h"
#include "capture_gate.h"
#include "cmd.h"
#include "event_queue.h"
#include "evt.h"
#include "frame_export.h"
#include "platform.h"
#include "sched.h"
#include "sl_security.h"   /* TBD_MPU_RETRY_MS: крок нагляду за MPU-6050 */
#include "smartlock_hooks.h"
#include "stats.h"

#include <stdio.h>

/* ---- I04: події з ISR і затримка реакції --------------------------------------------
 * ISR (platform_io.c) запам'ятовує такт DWT першого фронту B1 / PIR / MPU_INT. Задача,
 * що відповідає за вхід, забирає подію: затримка «фронт → реакція» йде в LAT, на PB1
 * (REACT) — імпульс, у EVT — два записи: момент фронту і момент реакції. */
enum
{
    LAT_B1 = 0,
    LAT_PIR,
    LAT_MPU,
    LAT_COUNT
};

static perf_latency_t s_lat[LAT_COUNT];

/* Імена — docs/metrics-spec.md §3.3: <подія> → <обробка>. alarm_triggered після
 * pir_handled логує FSM (K-модулі), бо рішення про тривогу приймає вона. */
static const char *const s_lat_evt_irq[LAT_COUNT]   = { "btn_b1_press", "pir_trig", "mpu_int" };
static const char *const s_lat_evt_react[LAT_COUNT] = { "btn_b1_handled", "pir_handled", "mpu_handled" };

static bool take(int i)
{
    uint64_t t_irq = 0U;

    if (!Perf_LatencyTake(&s_lat[i], &t_irq))
    {
        return false;
    }
    PROBE_ON(PLATFORM_PROBE_REACT);
    Evt_LogAt(t_irq, s_lat_evt_irq[i], EVT_NOARG);
    Evt_Log(s_lat_evt_react[i]);
    PROBE_OFF(PLATFORM_PROBE_REACT);
    return true;
}

/* ---- задачі ------------------------------------------------------------------------
 * Модулі не викликають FSM напряму: buttons / security / env кладуть подію в чергу
 * (SmartLock_PostEvent), fsm забирає її в наступному проході (event_queue.h). */
/* ЛР5 (K06): задачі, роботу яких тепер виконують AO (fsm → Lock, env → Env, camera → Camera,
 * storage → Storage, cmd → Console, logger → фон Console). Рядки таблиці лишаються, щоб STATS
 * мав ті самі рядки STAT, що й у ЛР3–ЛР4 (порівняння в звіті), але проходів через неї немає. */
static bool task_ao(void)
{
    return false;
}

/* ЛР4 (K06): без періоду. Задачу ОС будить фронт EXTI або таймер антидребезгу (пасивно
 * дедлайн дає SmartLock_ButtonsNextDueMs); у Super Loop прохід іде в кожному циклі. */
static bool task_buttons(void)
{
    bool b1 = take(LAT_B1);

    return SmartLock_ButtonsPoll(Platform_Millis(), b1) || b1;
}

/* ЛР4 (K03, C3): true лише під час AppTasks_SecurityEdgePass() — прохід за фронтом EXTI між кроками
 * сітки 20 мс. Прапорець ставить і знімає та сама задача security, спільного доступу немає. */
static bool s_security_edge_only;

/* ЛР5 (K04): прохід AO Security — геркон і PIR; MPU-6050 читає сам AO подією до I2cBus */
static bool s_security_mpu_check;
static bool s_security_mpu_due;

static bool task_security(void)
{
    bool     pir = take(LAT_PIR);
    bool     mpu = take(LAT_MPU);
    uint32_t now = Platform_Millis();

    bool     did;

    if (s_security_edge_only)
    {
        return SmartLock_SecurityEdgePoll(now, pir, mpu) || pir || mpu;
    }
    did = SlSecurity_PollInputs(now, pir);
    s_security_mpu_due = s_security_mpu_check && SlSecurity_MpuDue(now);
    return did || s_security_mpu_due || pir || mpu;
}

/* ---- I06: пам'ять (методичка §5.4) -------------------------------------------------
 * Формат — docs/metrics-spec.md §3.6 (M-07, M-08):
 *   STACK reserved=<Б> used=<Б> free=<Б>
 *   HEAP arena=<Б> used=<Б> free=<Б>
 * used стека — найглибша точка з моменту Platform_StackPaint() у main(), тож вона лише
 * росте. Нова пара рядків з'являється в лозі в момент, коли сценарій уперше дійшов
 * до глибшого виклику: останні STACK/HEAP у лозі S1–S3 = максимум за сценарій. */
#define MEM_LINE_LEN  64U

static uint32_t s_mem_stack;
static uint32_t s_mem_arena;

/* Рядки STACK і HEAP — одним знімком, щоб друкувати їх можна було нарізно */
static void mem_lines(char *stack, char *heap, size_t size)
{
    platform_heap_t h = { 0U, 0U, 0U };
    uint32_t reserved = Platform_StackReservedBytes();

    Platform_HeapInfo(&h);
    s_mem_stack = Platform_StackUsedBytes();
    s_mem_arena = h.arena;
    (void)snprintf(stack, size, "STACK reserved=%lu used=%lu free=%lu", (unsigned long)reserved,
                   (unsigned long)s_mem_stack,
                   (unsigned long)((reserved > s_mem_stack) ? (reserved - s_mem_stack) : 0U));
    (void)snprintf(heap, size, "HEAP arena=%lu used=%lu free=%lu", (unsigned long)h.arena,
                   (unsigned long)h.used, (unsigned long)h.free);
}

void AppTasks_PrintMem(void)
{
    char stack[MEM_LINE_LEN];
    char heap[MEM_LINE_LEN];

    mem_lines(stack, heap, sizeof(stack));
    printf("%s\r\n", stack);
    printf("%s\r\n", heap);
}

/* Піки пам'яті перевіряються раз на TBD_PERIOD_MEM_US, як у ЛР3 (там це була окрема
 * періодична задача mem): StackUsedBytes() проглядає зафарбований стек, щоб робити це
 * на кожному проході logger (10 мс), було б зайвим навантаженням */
static uint32_t s_mem_next_ms;

/* true — новий пік: час надрукувати STACK і HEAP */
static bool mem_peak(uint32_t now_ms)
{
    platform_heap_t h = { 0U, 0U, 0U };

    if ((int32_t)(now_ms - s_mem_next_ms) < 0)
    {
        return false;
    }
    s_mem_next_ms = now_ms + (TBD_PERIOD_MEM_US / 1000U);

    Platform_HeapInfo(&h);
    if ((Platform_StackUsedBytes() > s_mem_stack) || (h.arena > s_mem_arena))
    {
        Evt_Log("mem_peak");   /* I04: момент нового максимуму — у шкалі t_us */
        return true;
    }
    return false;
}

/* ЛР5 (H04): те, що робить task_logger(), але по одному рядку і без друку: його друкує AO
 * Console. Порядок той самий: STACK / HEAP, LOAD, EVT, рядок кадру. */
bool AppTasks_LogNextLine(char *out, size_t size)
{
    static char heap[MEM_LINE_LEN];   /* другий рядок пари чекає наступного виклику */

    Perf_TimeKeep();
    if (CaptureGate_Defers(CAPG_LOGGER))
    {
        return false;
    }
    if (heap[0] != '\0')
    {
        (void)snprintf(out, size, "%s", heap);
        heap[0] = '\0';
        return true;
    }
    if (mem_peak(Platform_Millis()))
    {
        char stack[MEM_LINE_LEN];

        mem_lines(stack, heap, sizeof(heap));
        (void)snprintf(out, size, "%s", stack);
        return true;
    }
    return Stats_LoadLine(out, size) || Evt_NextLine(out, size) || FrameExport_NextLine(out, size);
}

enum
{
    IDX_FSM = 0,
    IDX_BUTTONS,
    IDX_SECURITY,
    IDX_ENV,
    IDX_CAMERA,
    IDX_STORAGE,
    IDX_CMD,
    IDX_LOGGER,
    IDX_COUNT
};

bool AppTasks_ButtonsPass(void)  { return Sched_RunTask(IDX_BUTTONS); }

bool AppTasks_SecurityAoPass(bool mpu_check, bool *mpu_due)
{
    bool did;

    s_security_mpu_check = mpu_check;
    s_security_mpu_due = false;
    did = Sched_RunTask(IDX_SECURITY);   /* JITTER security — на початку обробки TICK (методичка §8.1) */
    *mpu_due = s_security_mpu_due;
    return did;
}

bool AppTasks_SecurityEdgePass(void)
{
    bool did;

    s_security_edge_only = true;
    did = Sched_RunTask(IDX_SECURITY);
    s_security_edge_only = false;
    return did;
}
/* ---- ініціалізація ----------------------------------------------------------------- */
void AppTasks_Init(void)
{
    Perf_Init();
    Evt_Init();
    SmartLock_EventsInit();
    Cmd_Reset();
    AppTasks_ResetLatency();
    s_mem_stack = 0U;
    s_mem_arena = 0U;
    s_mem_next_ms = Platform_Millis() + (TBD_PERIOD_MEM_US / 1000U);

    /* Імена і порядок — docs/rtos-design.md §2 і §7.1 п. 4 (ЛР3: uart → cmd + logger,
     * mem → logger). Індекс рядка = елемент enum idx_* (див. нижче). */
    Sched_Init();
    (void)Sched_Add("fsm",      task_ao,       PERIOD_FSM_US,          SCHED_NO_PROBE);
    (void)Sched_Add("buttons",  task_buttons,  PERIOD_BUTTONS_US,      SCHED_NO_PROBE);
    (void)Sched_Add("security", task_security, TBD_PERIOD_SECURITY_US, SCHED_NO_PROBE);
    (void)Sched_Add("env",      task_ao,       TBD_PERIOD_ENV_US,      SCHED_NO_PROBE);
    (void)Sched_Add("camera",   task_ao,       0U,                     SCHED_NO_PROBE);
    (void)Sched_Add("storage",  task_ao,       PERIOD_STORAGE_US,      SCHED_NO_PROBE);
    (void)Sched_Add("cmd",      task_ao,       PERIOD_CMD_US,          SCHED_NO_PROBE);
    (void)Sched_Add("logger",   task_ao,       PERIOD_LOGGER_US,       SCHED_NO_PROBE);
    Sched_Start();
}

void AppTasks_ResetLatency(void)
{
    /* STAT name=<...>_lat — затримки M-03 (metrics-spec §3.2). Пишуть buttons / security (пр. 6, 5),
     * скидає cmd (STATS RESET, пр. 3): секція, щоб не обнулити посеред Perf_LatencyTake */
    App_CriticalEnter();
    Perf_LatencyInit(&s_lat[LAT_B1],  "btn_b1_lat", PLATFORM_EV_LOCK_B1);
    Perf_LatencyInit(&s_lat[LAT_PIR], "pir_lat",    PLATFORM_EV_PIR);
    Perf_LatencyInit(&s_lat[LAT_MPU], "mpu_lat",    PLATFORM_EV_MPU_INT);
    App_CriticalExit();
}

int AppTasks_LatencyCount(void)
{
    return LAT_COUNT;
}

const perf_latency_t *AppTasks_Latency(int idx)
{
    return ((idx >= 0) && (idx < LAT_COUNT)) ? &s_lat[idx] : NULL;
}
