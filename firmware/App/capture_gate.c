/**
  ******************************************************************************
  * @file    capture_gate.c
  * @brief   ЛР4 (K04): прапорець «вікно зйомки» і рішення відкласти прохід (capture_gate.h).
  ******************************************************************************
  */
#include "capture_gate.h"

#include "app_os.h"

static volatile uint32_t s_depth;     /* 0 — вікно закрите; > 0 — відкрите (вкладення не розтягує вікно) */
static capture_gate_stats_t s_stats;

/* Навіщо і прапорець, і підняття пріоритету (К04, Д6). Підняття (app_rtos.c) зупиняє все, що
 * нижче за fsm: і проходи, що ще не почались, і ті, що вже почались і сплять. Прапорець — друга,
 * незалежна перевірка, на якій тримаються хостові тести (там немає планувальника) і збірка з
 * PRIO_CAMERA_CAPTURE == PRIO_CAMERA (підняття вимкнено), плюс лічильники відкладених проходів
 * у DIAG name=capgate. Порядок на межах: Begin — прапорець, потім підняття; End — прапорець
 * знято ДО повернення пріоритету, тож відкладені проходи, прокинуті в End, вже не бачать вікна. */
void CaptureGate_Begin(void)
{
    bool first;

    /* Begin і End викликає той, хто знімає (camera або cmd), а читають прапорець усі задачі:
     * лічильник змінюється в секції, щоб вкладений виклик не загубив зміну */
    App_CriticalEnter();
    first = (s_depth == 0U);
    s_depth++;
    if (first)
    {
        s_stats.windows++;
    }
    App_CriticalExit();
    if (first)
    {
        App_CaptureBegin();   /* прапорець уже піднято: задачі, що прокинулись, бачать вікно */
    }
}

void CaptureGate_End(void)
{
    bool last = false;

    App_CriticalEnter();
    if (s_depth != 0U)
    {
        s_depth--;
        last = (s_depth == 0U);
    }
    App_CriticalExit();
    if (last)
    {
        /* Прапорець уже знято, а пріоритет ще піднятий: хук (тіки, пріоритет) завершує зйомку,
         * і лише потім відкладена робота починається. Будимо тих, хто чекав: без цього вони
         * спали б до власного тайм-ауту. */
        App_CaptureEnd();
        App_OsWake(APP_TASK_STORAGE);
        App_OsWake(APP_TASK_LOGGER);
        /* env чекає на сітці (1 с), але на серії зйомок підряд її тік потрапляє у вікно щоразу
         * з тією ж імовірністю, що й частка вікон у часі (≈ 90 %): без пробудження нагляд за
         * I2C / DHT11 / BMP180 зникав би на хвилини (К04, С3) */
        App_OsWake(APP_TASK_ENV);
    }
}

void CaptureGate_LineGap(uint32_t next_line_us)
{
    if (s_depth != 0U)
    {
        App_CaptureLineGap(next_line_us);
    }
}

void CaptureGate_LineDone(void)
{
    if (s_depth != 0U)
    {
        App_CaptureLineDone();
    }
}

void CaptureGate_NoteLateLines(uint32_t n)
{
    s_stats.late_lines += n;
}

bool App_CaptureActive(void)
{
    return s_depth != 0U;
}

bool CaptureGate_Defers(capture_gate_task_t t)
{
    if (s_depth == 0U)
    {
        return false;
    }
    if ((unsigned)t < (unsigned)CAPG_COUNT)
    {
        /* Лічильник пише лише прохід своєї задачі */
        s_stats.deferred[t]++;
    }
    return true;
}

const capture_gate_stats_t *CaptureGate_Stats(void)
{
    return &s_stats;
}

uint32_t CaptureGate_LostTicks(uint32_t cyc0, uint32_t cyc1, uint32_t cpu_hz, uint32_t tick_hz,
                               uint32_t ticks0, uint32_t ticks1)
{
    uint32_t elapsed = (uint32_t)(cyc1 - cyc0);
    uint32_t counted = (uint32_t)(ticks1 - ticks0);
    uint64_t expected;

    if ((cpu_hz == 0U) || (tick_hz == 0U))
    {
        return 0U;
    }
    expected = (((uint64_t)elapsed * tick_hz) + (cpu_hz / 2U)) / cpu_hz;
    return (expected > counted) ? (uint32_t)(expected - counted) : 0U;
}

void CaptureGate_Reset(void)
{
    s_depth = 0U;
    s_stats = (capture_gate_stats_t){ 0U };
}
