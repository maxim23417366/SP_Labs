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
#include "bench.h"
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
static bool task_fsm(void)
{
    return SmartLock_FsmStep(Platform_Millis());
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

/* ЛР5 (K04): прохід AO Security — геркон і PIR; MPU-6050 читає сам AO подією до I2cBus. Ставить і
 * знімає той самий AO в одному кроці */
static bool s_security_ao;
static bool s_security_mpu_check;
static bool s_security_mpu_due;

static bool task_security(void)
{
    bool     pir = take(LAT_PIR);
    bool     mpu = take(LAT_MPU);
    uint32_t now = Platform_Millis();

    if (s_security_edge_only)
    {
        return SmartLock_SecurityEdgePoll(now, pir, mpu) || pir || mpu;
    }
    if (s_security_ao)
    {
        bool did = SlSecurity_PollInputs(now, pir);

        s_security_mpu_due = s_security_mpu_check && SlSecurity_MpuDue(now);
        return did || s_security_mpu_due || pir || mpu;
    }
    return SmartLock_SecurityPoll(now, pir, mpu) || pir || mpu;
}

static bool task_env(void)
{
    return SmartLock_EnvPoll(Platform_Millis());
}

/* I09: кадр охоронної події — захоплення (PB2) і запис у W25Q64 (PB12), camera.c */
static bool task_camera(void)
{
    return SmartLock_CameraPoll(Platform_Millis());
}

static bool task_storage(void)
{
    return SmartLock_StoragePoll(Platform_Millis());
}

/* cmd (ЛР4: перша половина колишньої uart): рядкові команди ЛР3 (STATS, MEM, PING —
 * cmd.c) і однолітерні команди стенда ЛР2, стеження за входами (g) */
static bool task_cmd(void)
{
    bool did = false;
    int  c;

    for (unsigned n = 0U; (n < UART_RX_PER_PASS) && ((c = Platform_UartGetChar()) != PLATFORM_UART_NONE); n++)
    {
        did = true;
        if (c == PLATFORM_UART_LOST)
        {
            Cmd_RxLost();       /* байти загублено — зіпсований рядок не виконувати */
        }
        else if (Cmd_Feed(c) == 0)
        {
            Bench_Command(c);   /* блокувальні діагностичні команди ЛР2 */
        }
    }
    Bench_Watch();
    return did;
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

/* logger (ЛР4: друга половина колишньої uart + mem): фоновий друк — рядок LOAD, EVT
 * порціями, піки STACK / HEAP, експорт кадру (CAM EXPORT) */
static bool task_logger(void)
{
    bool did = false;

    /* B2: 64-бітний час живе лише поки його хтось викликає частіше, ніж раз на 44,7 с
     * (переповнення DWT при 96 МГц). Sched_RunTask() робить це в кожному проході будь-якої
     * задачі; тут — ще раз і незалежно від таблиці: logger прокидається щонайбільше через
     * TBD_LOGGER_PERIOD_MS, тож час не «губиться» навіть за цілком тихої системи. */
    Perf_TimeKeep();

    /* mem_peak потрапляє в EVT цього ж проходу — як у ЛР3, де mem йшла перед uart */
    if (mem_peak(Platform_Millis()))
    {
        AppTasks_PrintMem();
        did = true;
    }
    if (Stats_PollLoad())   /* LOAD pct= раз на секунду (metrics-spec §3.5) */
    {
        did = true;
    }
    if (Evt_Flush(EVT_FLUSH_PER_PASS) != 0U)   /* I04: EVT друкуються порціями */
    {
        did = true;
    }
    if (FrameExport_Step())   /* I08: один рядок кадру за прохід (CAM EXPORT) */
    {
        did = true;
    }
    return did;
}

/* ---- період без «боргу» (спільна арифметика задач ОС і env) ---------------------------
 * Одиниці довільні (мс, тіки ОС); усе — різницями uint32_t зі знаком, тож обгортання
 * лічильника (0xFFFFFFFF → 0) і зсув на ±1 між двома джерелами часу нічого не ламають. */
void AppPeriod_Init(app_period_t *p, uint32_t now, uint32_t period)
{
    p->next   = now + period;
    p->period = period;
}

uint32_t AppPeriod_Wait(const app_period_t *p, uint32_t now, uint32_t min_wait)
{
    int32_t left = (int32_t)(p->next - now);

    return (left > 0) ? (uint32_t)left : min_wait;
}

bool AppPeriod_Due(app_period_t *p, uint32_t now, uint32_t early)
{
    if ((int32_t)(p->next - now) > (int32_t)early)
    {
        return false;
    }
    p->next += p->period;
    if ((int32_t)(p->next - now) <= (int32_t)early)
    {
        p->next = now + p->period;   /* пропустили кілька періодів — без «боргу» (як sched.c) */
    }
    return true;
}

/* Крок пробудження env вкладається в період ціле число разів і не повільніший за нагляд
 * за MPU-6050 (TBD_MPU_RETRY_MS) — інакше відновлення датчика відбувалось би рідше, ніж у ЛР3 */
_Static_assert((TBD_PERIOD_ENV_US / 1000U) % TBD_ENV_WAKE_MS == 0U, "env period must be a multiple of the wake step");
_Static_assert(TBD_ENV_WAKE_MS <= TBD_MPU_RETRY_MS, "env wake step must not exceed the MPU service period");

static app_period_t s_env_period;

/* ---- проходи для задач ОС ------------------------------------------------------------
 * Порядок у таблиці (AppTasks_Init) = ці індекси. Прохід = Sched_RunTask(): та сама
 * статистика, що в Super Loop. До AppTasks_Init() таблиці немає — прохід нічого не робить. */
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

bool AppTasks_FsmPass(void)      { return Sched_RunTask(IDX_FSM); }
bool AppTasks_ButtonsPass(void)  { return Sched_RunTask(IDX_BUTTONS); }
bool AppTasks_SecurityPass(void) { return Sched_RunTask(IDX_SECURITY); }

bool AppTasks_SecurityAoPass(bool mpu_check, bool *mpu_due)
{
    bool did;

    s_security_ao = true;
    s_security_mpu_check = mpu_check;
    s_security_mpu_due = false;
    did = Sched_RunTask(IDX_SECURITY);   /* JITTER security — на початку обробки TICK (методичка §8.1) */
    s_security_ao = false;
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
/* ЛР5 (H05): нагляд за MPU-6050 і рядки I2C,RECOVER. DHT11 і BMP180 веде AO Env, а MPU до K04 ще
 * належить задачам ЛР4, тож нагляд робить cmd. Раз на TBD_MPU_RETRY_MS, поза вікном зйомки. */
void AppTasks_SensorServicePass(void)
{
    if (Sched_Started() && !App_CaptureActive())
    {
        App_SensorService(Platform_Millis());
    }
}

bool AppTasks_EnvPass(void)
{
    uint32_t now_ms;
    bool     did = false;

    if (!Sched_Started())
    {
        return false;
    }
    /* K04: DHT11 (≈ 25 мс під призупиненим планувальником), BMP180 і нагляд за I2C не
     * починаються, поки камера читає лінії кадру. Період (s_env_period) не зсувається: прохід
     * наздожене наступне прокидання env, ≤ TBD_ENV_WAKE_MS після зйомки. */
    if (CaptureGate_Defers(CAPG_ENV))
    {
        return false;
    }
    now_ms = Platform_Millis();

    /* Те, що в Super Loop робив App_Loop() після Sched_RunOnce(): нагляд за MPU-6050 і
     * I2C (MPU,FAULT / MPU,RECOVER / I2C,RECOVER). Задача env пр. 2 і так тримає I2C
     * (м'ютекс H02 у Platform), тож окремої задачі не потрібно. App_SensorService() сама
     * не частіше ніж раз на TBD_MPU_RETRY_MS, зайві виклики майже безкоштовні. Поза
     * Sched_RunTask: у ЛР3 цей виклик теж не входив у STAT жодної задачі. */
    App_SensorService(now_ms);

    /* Задача ОС будить цей прохід кожні TBD_ENV_WAKE_MS, а DHT11 + BMP180 мають
     * період TBD_PERIOD_ENV_US: перший прохід — через період, без «боргу». Допуск
     * півкроку гасить розбіжність тіку ОС і TIM11 (±1 мс), як у Sched_RunTask(). */
    if (AppPeriod_Due(&s_env_period, now_ms, TBD_ENV_WAKE_MS / 2U))
    {
        did = Sched_RunTask(IDX_ENV);
    }
    return did;
}
bool AppTasks_CameraPass(void)   { return Sched_RunTask(IDX_CAMERA); }
bool AppTasks_StoragePass(void)
{
    /* K04: стирання й запис сторінок журналу — до кінця вікна зйомки (FIFO журналу чекає) */
    if (CaptureGate_Defers(CAPG_STORAGE))
    {
        return false;
    }
    return Sched_RunTask(IDX_STORAGE);
}
bool AppTasks_CmdPass(void)
{
    if (!Sched_Started())
    {
        return false;
    }
    /* K04: команда друкує відповідь і може тривати довго (STATS ≈ 0,12 с) — байти лишаються
     * в DMA-кільці UART до кінця вікна зйомки */
    if (CaptureGate_Defers(CAPG_CMD))
    {
        return false;
    }
    /* Те, що в Super Loop робив App_Loop() перед Sched_RunOnce(): трафік ЛР1 (команда l),
     * за замовчуванням вимкнено. Поза Sched_RunTask: у ЛР3 цей виклик теж не входив у STAT. */
    Platform_Poll();
    return Sched_RunTask(IDX_CMD);
}
bool AppTasks_LoggerPass(void)
{
    /* K04: друк (EVT, LOAD, STACK / HEAP, рядки кадру) — після вікна зйомки: один символ UART
     * ≈ 87 мкс, а рядок EVT блокує задачу на кілька мс. Час DWT тримаємо і тут. */
    if (CaptureGate_Defers(CAPG_LOGGER))
    {
        Perf_TimeKeep();
        return false;
    }
    return Sched_RunTask(IDX_LOGGER);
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
    AppPeriod_Init(&s_env_period, Platform_Millis(), TBD_PERIOD_ENV_US / 1000U);

    /* Імена і порядок — docs/rtos-design.md §2 і §7.1 п. 4 (ЛР3: uart → cmd + logger,
     * mem → logger). Індекс рядка = елемент enum idx_* (див. нижче). */
    Sched_Init();
    (void)Sched_Add("fsm",      task_fsm,      PERIOD_FSM_US,          SCHED_NO_PROBE);
    (void)Sched_Add("buttons",  task_buttons,  PERIOD_BUTTONS_US,      SCHED_NO_PROBE);
    (void)Sched_Add("security", task_security, TBD_PERIOD_SECURITY_US, SCHED_NO_PROBE);
    (void)Sched_Add("env",      task_env,      TBD_PERIOD_ENV_US,      SCHED_NO_PROBE);
    /* I09: PB2 / PB12 — захоплення кадру і запис кадру у Flash (camera.c; до I09 ці
     * канали показували security і env). Задача подієва: працює, лише коли FSM
     * запросила кадр, тож у звичайному проході коштує одну перевірку. */
    (void)Sched_Add("camera",   task_camera,   0U,                     SCHED_NO_PROBE);
    (void)Sched_Add("storage",  task_storage,  PERIOD_STORAGE_US,      SCHED_NO_PROBE);
    (void)Sched_Add("cmd",      task_cmd,      PERIOD_CMD_US,          SCHED_NO_PROBE);
    (void)Sched_Add("logger",   task_logger,   PERIOD_LOGGER_US,       SCHED_NO_PROBE);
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
