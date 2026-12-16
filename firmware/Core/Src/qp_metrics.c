/**
  ******************************************************************************
  * @file    qp_metrics.c
  * @brief   ЛР5 (I02): команда QSTAT — черги AO, черги відкладених подій, пули, втрати
  *          (методичка ЛР5 §8.4; формат — docs/metrics/metrics-spec.md §3.8).
  *
  *            QUEUE <AO> max_used=<n>/<довжина>     найбільша заповненість черги AO
  *            DEFER <AO> min_free=<n>/<місткість>   мінімальний запас черги відкладених (deferQ.nMin)
  *            POOL <номер> min_free=<n>/<блоків>    мінімальний запас пулу (QF_getPoolMin)
  *            LOST lines=<n> logs=<n>               рядки логу не прийнято / записи журналу відкинуто
  *
  *          Черга AO в порті ports/freertos — черга FreeRTOS, а QActive_getQueueMin() порт не
  *          підтримує. Тому найбільшу заповненість ловить traceQUEUE_RECEIVE: кількість подій
  *          росте, поки задача AO не працює, і зменшується лише тоді, коли вона забирає подію —
  *          отже максимум у момент забирання і є найбільшою заповненістю.
  *
  *          Лічильники вимірювальні (qp-design.md §8, виняток п. 4.1.4): пишуть queue.c і AO,
  *          читає лише QSTAT. QSTAT RESET скидає черги AO і черги відкладених подій;
  *          мінімум пулів QF скинути не дає (публічного API немає) — він від старту МК.
  ******************************************************************************
  */
#include "qp_metrics.h"
#include "app_os.h"
#include "ao.h"
#include "ao_log.h"
#include "sl_journal.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* Черги AO — за пріоритетом QP (1…QF_MAX_ACTIVE), як у методичці §8.4 */
static QActive const *s_ao[QF_MAX_ACTIVE + 1U];
static uint8_t        s_qMax[QF_MAX_ACTIVE + 1U];

/* Пули — у порядку QF_poolInit() (номер QF_getPoolMin = індекс + 1) */
static uint16_t s_poolTot[QF_MAX_EPOOL];
static uint8_t  s_poolN;

/* Черги відкладених подій: Storage (записи, команди), Console (рядки, лог), Flash (вікно зйомки),
 * Camera (запит тривоги, поки йде команда CAM … чи експорт, K05) */
#define QP_METRICS_MAX_DEFER  7U   /* Storage ×2, Console ×2, Flash, Camera; +1 запас */
static struct
{
    char const    *name;
    QEQueue const *q;
} s_defer[QP_METRICS_MAX_DEFER];
static uint8_t s_deferN;

void BSP_traceAo(QActive const * const ao)
{
    if ((ao != (QActive const *)0) && (ao->prio > 0U) && (ao->prio <= QF_MAX_ACTIVE))
    {
        s_ao[ao->prio] = ao;
    }
}

void BSP_tracePool(uint_fast16_t const nBlocks)
{
    if (s_poolN < QF_MAX_EPOOL)
    {
        s_poolTot[s_poolN] = (uint16_t)nBlocks;
        s_poolN++;
    }
}

void BSP_traceDefer(char const * const name, QEQueue const * const q)
{
    if ((s_deferN < QP_METRICS_MAX_DEFER) && (q != (QEQueue const *)0))
    {
        s_defer[s_deferN].name = name;
        s_defer[s_deferN].q    = q;
        s_deferN++;
    }
}

void QpMetrics_QueueRx(void const *q, unsigned long waiting)
{
    /* Викликається на кожному xQueueReceive / взятті семафора — лише порівняння вказівників */
    for (uint_fast8_t p = 1U; p <= QF_MAX_ACTIVE; ++p)
    {
        if ((s_ao[p] != (QActive const *)0) && ((void const *)s_ao[p]->eQueue == q))
        {
            if (waiting > s_qMax[p])
            {
                s_qMax[p] = (waiting > 0xFFUL) ? 0xFFU : (uint8_t)waiting;
            }
            break;
        }
    }
}

/* Ім'я задачі AO (QActive_setAttr(..., TASK_NAME_ATTR, ...)) без пробілів */
static void print_ao_name(QActive const *ao)
{
    char const *name = (ao->thread != (TaskHandle_t)0) ? pcTaskGetName(ao->thread) : (char const *)0;

    if ((name == (char const *)0) || (name[0] == '\0'))
    {
        printf("prio%u", (unsigned)ao->prio);
        return;
    }
    for (char const *c = name; *c != '\0'; c++)
    {
        putchar((*c == ' ') ? '_' : *c);
    }
}

static void qstat_print(void)
{
    /* Від вищого пріоритету до нижчого, як TASKS */
    for (uint_fast8_t p = QF_MAX_ACTIVE; p >= 1U; --p)
    {
        QActive const *ao = s_ao[p];
        uint8_t        max;
        unsigned long  len;

        if ((ao == (QActive const *)0) || (ao->eQueue == (QueueHandle_t)0))
        {
            continue;
        }
        taskENTER_CRITICAL();
        max = s_qMax[p];
        len = (unsigned long)uxQueueSpacesAvailable(ao->eQueue)
            + (unsigned long)uxQueueMessagesWaiting(ao->eQueue);
        taskEXIT_CRITICAL();

        printf("QUEUE ");
        print_ao_name(ao);
        printf(" max_used=%u/%lu\r\n", (unsigned)max, len);
    }

    for (uint_fast8_t i = 0U; i < s_deferN; i++)
    {
        unsigned nmin;
        unsigned cap;

        taskENTER_CRITICAL();
        nmin = (unsigned)s_defer[i].q->nMin;
        cap  = (unsigned)s_defer[i].q->end + 1U;   /* + frontEvt, QEQueue_init() */
        taskEXIT_CRITICAL();
        printf("DEFER %s min_free=%u/%u\r\n", s_defer[i].name, nmin, cap);
    }

    for (uint_fast8_t i = 0U; i < s_poolN; i++)
    {
        printf("POOL %u min_free=%u/%u\r\n", (unsigned)(i + 1U),
               (unsigned)QF_getPoolMin((uint_fast8_t)(i + 1U)), (unsigned)s_poolTot[i]);
    }

    printf("LOST lines=%lu logs=%lu\r\n", (unsigned long)AoLog_Rejected(),
           (unsigned long)SmartLock_JournalDropped());
}

static void qstat_reset(void)
{
    taskENTER_CRITICAL();
    (void)memset(s_qMax, 0, sizeof(s_qMax));
    for (uint_fast8_t i = 0U; i < s_deferN; i++)
    {
        /* nMin — поле QEQueue, яке QF лише зменшує; скидаємо до поточного запасу */
        QEQueue *q = (QEQueue *)(uintptr_t)s_defer[i].q;
        q->nMin = q->nFree;
    }
    taskEXIT_CRITICAL();
    printf("QSTAT,reset\r\n");
}

bool App_OsQstatCommand(const char *line)
{
    if (strcmp(line, "QSTAT") == 0)
    {
        qstat_print();
        return true;
    }
    if (strcmp(line, "QSTAT RESET") == 0)
    {
        qstat_reset();
        return true;
    }
    return false;
}
