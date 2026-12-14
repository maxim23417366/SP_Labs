/**
  ******************************************************************************
  * @file    os_metrics.c
  * @brief   ЛР4 (M01): метрики ОС у UART — команди TASKS і MEM (методичка §6.2–6.4).
  *
  *          Формати — docs/metrics/metrics-spec.md §3.7 (їх читає scripts/parse_uart_logs.py):
  *            TASKS_BEGIN total=<такти DWT>
  *            TASK name=<ім'я> prio=<пріоритет> runtime=<такти DWT> pct=<x.y>
  *            TASKS_END
  *            STACK task=<ім'я> reserved=<Б> used=<Б> free=<Б>   (кожна задача, потім task=MSP)
  *            OSHEAP free=<Б> min_ever_free=<Б> total=<Б>
  *
  *          TASKS показує час CPU задач від останнього TASKS RESET (або від старту),
  *          тож сценарій починають з TASKS RESET. Лічильник — 64-бітний DWT
  *          (AppRtos_RunTimeCounter), переповнень за прогін немає.
  *
  *          uxTaskGetSystemState() на час збору зупиняє планувальник, тому TASKS і MEM
  *          надсилають лише після вимірювань (S1–S3), а не під час них. Сам App ці функції
  *          не викликає: лише команди MEM і TASKS у cmd.c.
  ******************************************************************************
  */
#include "app_os.h"
#include "perf.h"
#include "platform.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>
#include <string.h>

/* 8 задач застосунку + IDLE + Tmr Svc = 10; запас — для задач сценаріїв ОС (H05).
 * ЛР5 (K02): + задачі AO (до 9) поки задачі ЛР4 ще є — 24, інакше uxTaskGetSystemState поверне 0 */
#define OS_METRICS_MAX_TASKS  24U

static TaskStatus_t s_st[OS_METRICS_MAX_TASKS];

/* Знімок TASKS RESET: лічильник кожної задачі і загальний час на момент скидання */
static TaskHandle_t s_base_task[OS_METRICS_MAX_TASKS];
static uint64_t     s_base_rt[OS_METRICS_MAX_TASKS];
static uint64_t     s_base_total;
static UBaseType_t  s_base_n;

static bool os_started(void)
{
    return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

/* Знімок станів усіх задач; задачі впорядковано за пріоритетом (вищий — першим),
 * щоб вивід не змінював порядок від виклику до виклику */
static UBaseType_t collect(uint64_t *total)
{
    configRUN_TIME_COUNTER_TYPE t = 0U;
    UBaseType_t n = uxTaskGetSystemState(s_st, OS_METRICS_MAX_TASKS, &t);

    for (UBaseType_t i = 1U; i < n; i++)
    {
        TaskStatus_t cur = s_st[i];
        UBaseType_t j = i;

        while ((j > 0U) && ((s_st[j - 1U].uxBasePriority < cur.uxBasePriority) ||
                            ((s_st[j - 1U].uxBasePriority == cur.uxBasePriority) &&
                             (strcmp(s_st[j - 1U].pcTaskName, cur.pcTaskName) > 0))))
        {
            s_st[j] = s_st[j - 1U];
            j--;
        }
        s_st[j] = cur;
    }
    if (total != NULL)
    {
        *total = (uint64_t)t;
    }
    return n;
}

/* Ім'я без пробілів: «Tmr Svc» → «Tmr_Svc» (у рядку TASK / STACK ім'я — одне слово) */
static void print_name(const char *name)
{
    for (const char *p = name; *p != '\0'; p++)
    {
        putchar((*p == ' ') ? '_' : *p);
    }
}

static uint64_t base_of(TaskHandle_t h)
{
    for (UBaseType_t i = 0U; i < s_base_n; i++)
    {
        if (s_base_task[i] == h)
        {
            return s_base_rt[i];
        }
    }
    return 0U;   /* задача з'явилась після TASKS RESET — рахується від нуля */
}

static void tasks_reset(void)
{
    s_base_n = collect(&s_base_total);
    for (UBaseType_t i = 0U; i < s_base_n; i++)
    {
        s_base_task[i] = s_st[i].xHandle;
        s_base_rt[i]   = (uint64_t)s_st[i].ulRunTimeCounter;
    }
    printf("TASKS,reset\r\n");
}

static void tasks_print(void)
{
    char buf[21];
    uint64_t total = 0U;
    UBaseType_t n = collect(&total);
    uint64_t span = total - s_base_total;

    (void)Perf_FormatU64(buf, sizeof(buf), span);
    printf("TASKS_BEGIN total=%s\r\n", buf);
    for (UBaseType_t i = 0U; i < n; i++)
    {
        uint64_t rt = (uint64_t)s_st[i].ulRunTimeCounter - base_of(s_st[i].xHandle);
        /* частка з одним знаком після коми, із округленням: 0,05 % → 0.1 */
        uint32_t pct10 = (span != 0U) ? (uint32_t)((rt * 1000U + span / 2U) / span) : 0U;

        printf("TASK name=");
        print_name(s_st[i].pcTaskName);
        (void)Perf_FormatU64(buf, sizeof(buf), rt);
        printf(" prio=%lu runtime=%s pct=%lu.%lu\r\n", (unsigned long)s_st[i].uxBasePriority, buf,
               (unsigned long)(pct10 / 10U), (unsigned long)(pct10 % 10U));
    }
    printf("TASKS_END\r\n");
}

bool App_OsTasksCommand(const char *line)
{
    bool reset;

    if (strcmp(line, "TASKS") == 0)
    {
        reset = false;
    }
    else if (strcmp(line, "TASKS RESET") == 0)
    {
        reset = true;
    }
    else
    {
        return false;
    }

    if (!os_started())
    {
        printf("# TASKS: scheduler not started\r\n");
    }
    else if (reset)
    {
        tasks_reset();
    }
    else
    {
        tasks_print();
    }
    return true;
}

void App_OsPrintMem(void)
{
    if (!os_started())
    {
        return;
    }

    UBaseType_t n = collect(NULL);

    for (UBaseType_t i = 0U; i < n; i++)
    {
        /* Стек росте вниз: від pxStackBase (найнижча адреса) до pxEndOfStack
         * (configRECORD_STACK_HIGH_ADDRESS = 1); high water mark — у словах. Ядро вирівнює вершину
         * стека на 8 Б, тож reserved буває на 4 Б менше заданого розміру (160 слів → 636 Б) */
        uint32_t reserved = (uint32_t)((s_st[i].pxEndOfStack - s_st[i].pxStackBase) + 1) *
                            (uint32_t)sizeof(StackType_t);
        uint32_t free_b = (uint32_t)s_st[i].usStackHighWaterMark * (uint32_t)sizeof(StackType_t);
        uint32_t used = (reserved > free_b) ? (reserved - free_b) : 0U;

        printf("STACK task=");
        print_name(s_st[i].pcTaskName);
        printf(" reserved=%lu used=%lu free=%lu\r\n", (unsigned long)reserved,
               (unsigned long)used, (unsigned long)free_b);
    }
    /* Стек переривань: ті самі числа, що рядок ЛР3 «STACK reserved=…» (Platform, фарбування стека) */
    uint32_t msp_res  = Platform_StackReservedBytes();
    uint32_t msp_used = Platform_StackUsedBytes();

    printf("STACK task=MSP reserved=%lu used=%lu free=%lu\r\n", (unsigned long)msp_res,
           (unsigned long)msp_used, (unsigned long)((msp_res > msp_used) ? (msp_res - msp_used) : 0U));
    /* heap_4 ініціалізується лише першим pvPortMalloc. Поки жодного виділення не було (усі
     * об'єкти ОС статичні), xPortGetFreeHeapSize() і xPortGetMinimumEverFreeHeapSize() повертають 0,
     * хоча heap порожній. Тоді друкуємо free = min_ever_free = total і пояснення окремим рядком. */
    HeapStats_t hs;
    size_t heap_free = xPortGetFreeHeapSize();
    size_t heap_min  = xPortGetMinimumEverFreeHeapSize();

    vPortGetHeapStats(&hs);
    if (hs.xNumberOfSuccessfulAllocations == 0U)
    {
        heap_free = configTOTAL_HEAP_SIZE;
        heap_min  = configTOTAL_HEAP_SIZE;
        printf("# OSHEAP: no pvPortMalloc yet (all kernel objects static), heap unused\r\n");
    }
    printf("OSHEAP free=%lu min_ever_free=%lu total=%lu\r\n", (unsigned long)heap_free,
           (unsigned long)heap_min, (unsigned long)configTOTAL_HEAP_SIZE);
}
