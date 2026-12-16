/**
  ******************************************************************************
  * @file    os_cost.c
  * @brief   ЛР4 (M02): вартість ОС (методичка §6.5) і трасування задач.
  *
  *          Усе вмикається лише прапорцями окремої вимірювальної збірки, у S1–S3 обидва 0:
  *            SL_OS_COST=1    — імпульс тіку на PB0 і команда OSCOST CTX;
  *            SL_RTOS_TRACE=1 — запис перемикань задач і команда TRACE.
  *          Збірка: make clean && make flash EXTRA_DEFS="-DSL_OS_COST=1"
  *          Результати — docs/metrics/os-cost.md.
  *
  *          Тік (SL_OS_COST): PB0 = 1 на початку xTaskIncrementTick (traceTASK_INCREMENT_TICK),
  *          PB0 = 0 у хуку тіку (AppRtos_TickExtra). На аналізаторі: період імпульсів — частота тіку,
  *          ширина — робота ядра на кожен тік.
  *
  *          OSCOST CTX (SL_OS_COST): задача AO Console (пріоритет 3) будить xTaskNotifyGive задачу ctxhi
  *          (пріоритет 6), яка чекає в ulTaskNotifyTake. Час від DWT перед xTaskNotifyGive до DWT
  *          одразу після ulTaskNotifyTake — перемикання контексту; 100 повторів, min / avg / max:
  *            OSCOST name=ctx_switch n=<n> min_cyc=… avg_cyc=… max_cyc=… min_ns=… avg_ns=… max_ns=…
  *
  *          TRACE (SL_RTOS_TRACE): traceTASK_SWITCHED_IN кладе в кільцевий буфер такт DWT і задачу;
  *          команда друкує останні TRACE_DEPTH перемикань (formats: metrics-spec.md §3.7) і чистить буфер:
  *            TRACE_BEGIN n=<k>
  *            TRACE t_us=<час DWT, та сама шкала, що EVT> task=<ім'я>
  *            TRACE_END
  ******************************************************************************
  */
#include "app_os.h"
#include "perf.h"
#include "platform.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>
#include <string.h>

/* DWT_CYCCNT напряму (без CMSIS): та сама шкала, що Platform_Cycles() і EVT */
#ifndef DWT_CYCCNT
#define DWT_CYCCNT  (*(volatile uint32_t *)0xE0001004UL)
#endif

static inline bool sched_running(void)
{
    return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

/* ---- Тік і перемикання контексту (SL_OS_COST) ------------------------------------ */

#if SL_OS_COST

#define CTX_PRIO     6U     /* вища за Console (3), як у ЛР4: ctxhi витісняє Console одразу */
#define CTX_WORDS    128U
#define CTX_REPEATS  100U

static StaticTask_t s_ctx_tcb;
static StackType_t  s_ctx_stk[CTX_WORDS] __attribute__((aligned(8)));
static TaskHandle_t s_ctx_task;
static volatile uint32_t s_ctx_t0;
static volatile uint32_t s_ctx_dt;

/* traceTASK_INCREMENT_TICK — початок роботи ядра на тіку */
void OsCost_TickBegin(void)
{
    PROBE_ON(PLATFORM_PROBE_LOOP);
}

/* Хук тіку (кінець xTaskIncrementTick): замінює слабку порожню версію з app_rtos.c */
void AppRtos_TickExtra(void)
{
    PROBE_OFF(PLATFORM_PROBE_LOOP);
}

static void ctx_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_ctx_dt = DWT_CYCCNT - s_ctx_t0;   /* перша дія після пробудження */
    }
}

static void cycles_to_ns(char *buf, size_t size, uint32_t cyc)
{
    (void)snprintf(buf, size, "%lu",
                   (unsigned long)(((uint64_t)cyc * 1000000000U) / Platform_CpuHz()));
}

static void ctx_measure(void)
{
    uint32_t mn = UINT32_MAX;
    uint32_t mx = 0U;
    uint64_t sum = 0U;
    char a[12];
    char b[12];
    char c[12];

    if (s_ctx_task == NULL)
    {
        s_ctx_task = xTaskCreateStatic(ctx_task, "ctxhi", CTX_WORDS, NULL, CTX_PRIO, s_ctx_stk,
                                       &s_ctx_tcb);
    }

    for (uint32_t i = 0U; i < CTX_REPEATS; i++)
    {
        s_ctx_t0 = DWT_CYCCNT;
        xTaskNotifyGive(s_ctx_task);   /* ctxhi вища — перемикання тут же, Console продовжить після */

        uint32_t dt = s_ctx_dt;
        if (dt < mn) { mn = dt; }
        if (dt > mx) { mx = dt; }
        sum += dt;
    }

    uint32_t avg = (uint32_t)(sum / CTX_REPEATS);

    cycles_to_ns(a, sizeof(a), mn);
    cycles_to_ns(b, sizeof(b), avg);
    cycles_to_ns(c, sizeof(c), mx);
    printf("OSCOST name=ctx_switch n=%lu min_cyc=%lu avg_cyc=%lu max_cyc=%lu min_ns=%s avg_ns=%s max_ns=%s\r\n",
           (unsigned long)CTX_REPEATS, (unsigned long)mn, (unsigned long)avg, (unsigned long)mx,
           a, b, c);
}

#endif /* SL_OS_COST */

/* ---- Трасування перемикань (SL_RTOS_TRACE) --------------------------------------- */

#if SL_RTOS_TRACE

#define TRACE_DEPTH  256U   /* степінь двійки; 8 Б на запис — 2 КБ RAM */

typedef struct
{
    uint32_t     cyc;
    TaskHandle_t task;
} trace_rec_t;

static trace_rec_t s_trace[TRACE_DEPTH];
static uint32_t    s_trace_n;   /* скільки записано від останнього TRACE (може бути > TRACE_DEPTH) */
static trace_rec_t s_trace_copy[TRACE_DEPTH];

/* traceTASK_SWITCHED_IN: виконується в ядрі (vTaskSwitchContext), коли нова задача вже обрана */
void OsCost_TraceSwitchedIn(void)
{
    trace_rec_t *r = &s_trace[s_trace_n & (TRACE_DEPTH - 1U)];

    r->cyc  = DWT_CYCCNT;
    r->task = xTaskGetCurrentTaskHandle();
    s_trace_n++;
}

static void trace_print(void)
{
    uint32_t n;
    uint32_t first;
    char t_us[21];

    /* Знімок під критичною секцією: ядро не допише буфер посеред копіювання */
    taskENTER_CRITICAL();
    n = s_trace_n;
    memcpy(s_trace_copy, s_trace, sizeof(s_trace));
    s_trace_n = 0U;
    taskEXIT_CRITICAL();

    first = (n > TRACE_DEPTH) ? (n - TRACE_DEPTH) : 0U;
    printf("TRACE_BEGIN n=%lu\r\n", (unsigned long)(n - first));
    for (uint32_t i = first; i < n; i++)
    {
        const trace_rec_t *r = &s_trace_copy[i & (TRACE_DEPTH - 1U)];

        (void)Perf_FormatU64(t_us, sizeof(t_us), Perf_CyclesStampToUs64(r->cyc));
        printf("TRACE t_us=%s task=", t_us);
        for (const char *p = pcTaskGetName(r->task); *p != '\0'; p++)
        {
            putchar((*p == ' ') ? '_' : *p);
        }
        printf("\r\n");
    }
    printf("TRACE_END\r\n");
}

#endif /* SL_RTOS_TRACE */

/* ---- Команди --------------------------------------------------------------------- */

bool App_OsCostCommand(const char *line)
{
    if (strcmp(line, "OSCOST CTX") == 0)
    {
#if SL_OS_COST
        if (sched_running())
        {
            ctx_measure();
        }
#else
        printf("# OSCOST: build with EXTRA_DEFS=\"-DSL_OS_COST=1\"\r\n");
#endif
        return true;
    }
    if (strcmp(line, "TRACE") == 0)
    {
#if SL_RTOS_TRACE
        if (sched_running())
        {
            trace_print();
        }
#else
        printf("# TRACE: build with EXTRA_DEFS=\"-DSL_RTOS_TRACE=1\"\r\n");
#endif
        return true;
    }
    return false;
}
