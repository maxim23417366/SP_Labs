/**
  ******************************************************************************
  * @file    os_scenario.c
  * @brief   ЛР4 (H05): збірки сценаріїв ОС (docs/lab_4/os-scenarios.md §1).
  *
  *          Кожен сценарій вмикається лише у своїй збірці: make build OS_SCENARIO=N
  *          [OS_VARIANT=A|B] (кореневий Makefile задає -DOS_SCENARIO=N і параметри
  *          ядра). У звичайній прошивці ЛР4 цей файл порожній, і діють слабкі
  *          OsScenario_Start() / AppRtos_TickExtra() з app_rtos.c.
  *
  *          Задачі сценаріїв статичні й створюються в OsScenario_Start() — після
  *          задач прошивки, до vTaskStartScheduler() (app_rtos.c). Перший рядок
  *          кожної збірки після банера і self-test:
  *              OS_SCENARIO n=<N> log=<ім'я логу> tick_hz=<тік>
  *          Числа з префіксом TBD_ — стартові (os-scenarios.md).
  ******************************************************************************
  */
#include "app_rtos.h"

#if defined(OS_SCENARIO)

#include <stdio.h>

#include "app.h"
#include "app_rtos_cfg.h"
#include "evt.h"
#include "platform.h"
#include "platform_os.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "timers.h"

#ifndef OS_SCENARIO_NAME
#define OS_SCENARIO_NAME "OS-?"
#endif

#define MS(ms)          ((TickType_t)platform_os_ticks(ms))
#define TASK_WORDS      256U

/* Зайняти CPU на us мікросекунд без блокування (лічильник DWT) */
__attribute__((unused)) static void spin_us(uint32_t us)
{
  uint32_t start = Platform_Cycles();

  while (Platform_CyclesToUs(Platform_Cycles() - start) < us)
  {
  }
}

__attribute__((unused)) static void sleep_forever(void)
{
  for (;;)
  {
    vTaskDelay(MS(60000U));
  }
}

#define STATIC_TASK(name)                                    \
  static StaticTask_t s_tcb_##name;                          \
  static StackType_t  s_stk_##name[TASK_WORDS] __attribute__((aligned(8)))

#define CREATE_TASK(fn, name, prio)                                                      \
  do                                                                                     \
  {                                                                                      \
    TaskHandle_t h_ = xTaskCreateStatic((fn), #name, TASK_WORDS, NULL, (prio),           \
                                        s_stk_##name, &s_tcb_##name);                    \
    configASSERT(h_ != NULL);                                                            \
  } while (0)

/* ======================================================================================
 * 1. Інверсія пріоритетів: mSpi — м'ютекс (A) або двійковий семафор (B, -DPLATFORM_SPI_BINARY_SEM)
 *
 *    holder (пр. 1, як camera) тримає mSpi ≈ 0,85 с, читаючи сторінки W25Q64 (той самий
 *    обсяг SPI-роботи, що й запис кадру); probe (пр. 3, як storage) у цей час намагається
 *    взяти mSpi — мітки spi_wait_start / spi_wait_done; hog (пр. 2) кожну секунду займає CPU
 *    на 300 мс. Без успадкування пріоритету hog витісняє holder і очікування probe росте.
 * ====================================================================================== */
#if OS_SCENARIO == 1

#define OS1_START_MS        10000U   /* старт після self-test і стабілізації */
#define OS1_HOLDS           10U      /* скільки разів тримати mSpi */
#define OS1_INTERVAL_MS     5000U    /* між утриманнями (як ≥ 5 с між MOTION) */
#define TBD_OS1_HOLD_MS     850U     /* скільки триває робота під mSpi без витіснення */
#define TBD_HOG_PERIOD_MS   1000U
#define TBD_HOG_BURST_MS    300U
#define TBD_JRNL_TEST_MS    100U     /* як часто probe пробує взяти mSpi */
#define OS1_PAGE            256U

STATIC_TASK(holder);
STATIC_TASK(probe);
STATIC_TASK(hog);

static volatile uint8_t s_holding;
static uint8_t          s_page[OS1_PAGE];

static bool read_page(uint32_t i)
{
  return w25q64_read(&app_devices.flash, (i % 4096U) * OS1_PAGE, s_page, OS1_PAGE) == DEV_OK;
}

static void holder_task(void *arg)
{
  uint32_t start;
  uint32_t us8;
  uint32_t reads;

  (void)arg;
  vTaskDelay(MS(OS1_START_MS));
  if (app_devices.flash_status != DEV_OK)
  {
    printf("OS1 skip flash_status=%d\r\n", (int)app_devices.flash_status);
    sleep_forever();
  }
  /* Калібрування до старту hog: скільки читань сторінки дають TBD_OS1_HOLD_MS. Робота
   * фіксована кількістю читань, тож витіснення задачі подовжує утримання — у цьому суть. */
  start = Platform_Cycles();
  for (uint32_t i = 0U; i < 8U; i++)
  {
    (void)read_page(i);
  }
  us8   = Platform_CyclesToUs(Platform_Cycles() - start);
  reads = (us8 == 0U) ? 1000U : ((TBD_OS1_HOLD_MS * 1000U * 8U) / us8);
  printf("OS1 calib reads=%lu us_per_read=%lu\r\n", (unsigned long)reads, (unsigned long)(us8 / 8U));

  for (uint32_t h = 0U; h < OS1_HOLDS; h++)
  {
    (void)platform_os_lock(PLATFORM_LOCK_SPI, TBD_SPI_MUTEX_MS);
    s_holding = 1U;
    PROBE_ON(PLATFORM_PROBE_STORAGE);
    Evt_LogArg("spi_hold_start", h);
    for (uint32_t i = 0U; i < reads; i++)
    {
      (void)read_page(i);   /* вкладене блокування mSpi всередині драйвера */
    }
    Evt_LogArg("spi_hold_done", h);
    PROBE_OFF(PLATFORM_PROBE_STORAGE);
    s_holding = 0U;
    platform_os_unlock(PLATFORM_LOCK_SPI);
    vTaskDelay(MS(OS1_INTERVAL_MS));
  }
  printf("OS1 done holds=%u\r\n", (unsigned)OS1_HOLDS);
  sleep_forever();
}

static void probe_task(void *arg)
{
  uint8_t sr1;

  (void)arg;
  for (;;)
  {
    vTaskDelay(MS(TBD_JRNL_TEST_MS));
    if (s_holding == 0U)
    {
      continue;
    }
    Evt_Log("spi_wait_start");
    (void)platform_os_lock(PLATFORM_LOCK_SPI, TBD_SPI_MUTEX_MS);
    Evt_Log("spi_wait_done");
    (void)w25q64_read_status(&app_devices.flash, &sr1);
    platform_os_unlock(PLATFORM_LOCK_SPI);
  }
}

static void hog_task(void *arg)
{
  TickType_t last;

  (void)arg;
  vTaskDelay(MS(OS1_START_MS));
  last = xTaskGetTickCount();
  for (;;)
  {
    vTaskDelayUntil(&last, MS(TBD_HOG_PERIOD_MS));
    PROBE_ON(PLATFORM_PROBE_LOOP);
    spin_us(TBD_HOG_BURST_MS * 1000U);
    PROBE_OFF(PLATFORM_PROBE_LOOP);
  }
}

static void scenario_start(void)
{
  CREATE_TASK(holder_task, holder, PRIO_CAMERA);     /* 1 */
  CREATE_TASK(hog_task,    hog,    PRIO_CAMERA + 1U); /* 2: між camera і storage */
  CREATE_TASK(probe_task,  probe,  PRIO_STORAGE);    /* 3 */
}

/* ======================================================================================
 * 2. Переповнення стека env: лише параметри збірки (TBD_STACK_ENV_WORDS,
 *    configCHECK_FOR_STACK_OVERFLOW 2 / 0) — коду не потрібно.
 * ====================================================================================== */
#elif OS_SCENARIO == 2

static void scenario_start(void)
{
  printf("OS2 env_stack_words=%u check=%u\r\n", (unsigned)TBD_STACK_ENV_WORDS,
         (unsigned)configCHECK_FOR_STACK_OVERFLOW);
}

/* ======================================================================================
 * 3. Голодування: busy (пр. 5) через 30 с активно чекає прапорця 10 с; знімає його
 *    програмний таймер (Tmr Svc, пр. 7 — він виконується і під час голодування).
 * ====================================================================================== */
#elif OS_SCENARIO == 3

#define TBD_BUSY_PRIO       5U
#define TBD_BUSY_START_S    30U
#define TBD_BUSY_WINDOW_S   10U

STATIC_TASK(busy);
static StaticTimer_t     s_tmr_buf;
static TimerHandle_t     s_tmr;
static volatile uint8_t  s_busy;

static void busy_end_cb(TimerHandle_t t)
{
  (void)t;
  s_busy = 0U;
}

static void busy_task(void *arg)
{
  uint32_t spins = 0U;

  (void)arg;
  vTaskDelay(MS(TBD_BUSY_START_S * 1000U));
  s_busy = 1U;
  Evt_Log("busy_start");
  (void)xTimerStart(s_tmr, 0U);
  while (s_busy != 0U)
  {
    spins++;   /* без блокування: нижчі задачі не отримують CPU */
  }
  Evt_Log("busy_end");
  printf("OS3 busy_done window_s=%u spins=%lu\r\n", (unsigned)TBD_BUSY_WINDOW_S, (unsigned long)spins);
  sleep_forever();
}

static void scenario_start(void)
{
  s_tmr = xTimerCreateStatic("tmrBusy", MS(TBD_BUSY_WINDOW_S * 1000U), pdFALSE, NULL,
                             busy_end_cb, &s_tmr_buf);
  configASSERT(s_tmr != NULL);
  CREATE_TASK(busy_task, busy, TBD_BUSY_PRIO);
}

/* ======================================================================================
 * 4. Вичерпання черги: окрема статична черга ОС глибиною 8 (qFsm у K03 — кільце App, у
 *    нього не можна відправляти з тайм-аутом). Генератор (пр. 5) 5 с кладе події з
 *    частотою 1 000 Гц; споживач (пр. 4, як fsm) обробляє подію ≥ 5 мс.
 *    A — відправка без очікування, B — з тайм-аутом 10 мс (OS_VARIANT_B=1).
 * ====================================================================================== */
#elif OS_SCENARIO == 4

#define OS4_QLEN            8U       /* як TBD_EVQ_LEN */
#define OS4_START_MS        10000U
#define TBD_FLOOD_HZ        1000U
#define TBD_FLOOD_S         5U
#define TBD_FSM_COST_MS     5U
#define TBD_GEN_PRIO        5U
#define TBD_SEND_TIMEOUT_MS 10U

STATIC_TASK(gen);
STATIC_TASK(cons);
static StaticQueue_t     s_q_buf;
static uint8_t           s_q_store[OS4_QLEN * sizeof(uint32_t)];
static QueueHandle_t     s_q;
static volatile uint32_t s_received;

static void cons_task(void *arg)
{
  uint32_t v;

  (void)arg;
  for (;;)
  {
    if (xQueueReceive(s_q, &v, portMAX_DELAY) == pdTRUE)
    {
      s_received++;
      vTaskDelay(MS(TBD_FSM_COST_MS));   /* «обробка» — не швидше за 5 мс */
    }
  }
}

static void gen_task(void *arg)
{
  const TickType_t wait = OS_VARIANT_B ? MS(TBD_SEND_TIMEOUT_MS) : 0U;
  const uint32_t   n    = TBD_FLOOD_HZ * TBD_FLOOD_S;
  TickType_t       period = (TickType_t)(configTICK_RATE_HZ / TBD_FLOOD_HZ);
  TickType_t       last;
  uint32_t         sent = 0U;
  uint32_t         dropped = 0U;

  (void)arg;
  if (period == 0U)
  {
    period = 1U;
  }
  vTaskDelay(MS(OS4_START_MS));
  Evt_Log("osq_start");
  last = xTaskGetTickCount();
  for (uint32_t i = 0U; i < n; i++)
  {
    sent++;
    if (xQueueSend(s_q, &i, wait) != pdTRUE)
    {
      dropped++;
    }
    vTaskDelayUntil(&last, period);
  }
  Evt_Log("osq_end");
  vTaskDelay(MS((OS4_QLEN + 2U) * TBD_FSM_COST_MS * 2U));   /* дочекатись, поки черга спорожніє */
  printf("OSQ sent=%lu received=%lu dropped=%lu\r\n", (unsigned long)sent,
         (unsigned long)s_received, (unsigned long)dropped);
  sleep_forever();
}

static void scenario_start(void)
{
  s_q = xQueueCreateStatic(OS4_QLEN, sizeof(uint32_t), s_q_store, &s_q_buf);
  configASSERT(s_q != NULL);
  vQueueAddToRegistry(s_q, "qOsTest");
  CREATE_TASK(cons_task, cons, PRIO_FSM);
  CREATE_TASK(gen_task,  gen,  TBD_GEN_PRIO);
}

/* ======================================================================================
 * 5. Вичерпання heap ОС: через 10 с одне динамічне створення черги, більше за heap
 *    (configTOTAL_HEAP_SIZE задає make) → vApplicationMallocFailedHook → FATAL malloc_failed.
 * ====================================================================================== */
#elif OS_SCENARIO == 5

#define OS5_START_MS   10000U
#ifndef OS_DYN_BYTES
#define OS_DYN_BYTES   2048U     /* TBD_DYN_BYTES: більше за heap збірки (1 024 Б) */
#endif

STATIC_TASK(heap);

static void heap_task(void *arg)
{
  (void)arg;
  vTaskDelay(MS(OS5_START_MS));
  {
    /* heap_4 ініціалізується лише першим pvPortMalloc: до нього xPortGetFreeHeapSize() = 0, хоча
     * heap порожній (стенд, 745fba5). Як у MEM (M01, os_metrics.c): тоді free = total. */
    HeapStats_t hs;
    size_t      heap_free = xPortGetFreeHeapSize();
    size_t      heap_min  = xPortGetMinimumEverFreeHeapSize();

    vPortGetHeapStats(&hs);
    if (hs.xNumberOfSuccessfulAllocations == 0U)
    {
      heap_free = configTOTAL_HEAP_SIZE;
      heap_min  = configTOTAL_HEAP_SIZE;
    }
    printf("OSHEAP free=%u min_ever_free=%u total=%u\r\n", (unsigned)heap_free, (unsigned)heap_min,
           (unsigned)configTOTAL_HEAP_SIZE);
  }
  printf("OS5 alloc bytes=%u\r\n", (unsigned)OS_DYN_BYTES);
  (void)xQueueCreate(1U, OS_DYN_BYTES);   /* не вдасться: хук зупиняє МК */
  printf("OS5 alloc returned (hook did not stop)\r\n");
  sleep_forever();
}

static void scenario_start(void)
{
  CREATE_TASK(heap_task, heap, PRIO_CAMERA);
}

/* ======================================================================================
 * 6. Частота тіку 1000 / 100 Гц (configTICK_RATE_HZ задає make): прошивка звичайна, тік
 *    перемикає PB0 (PROBE_LOOP) — частоту й тривалість тіку видно на аналізаторі.
 * ====================================================================================== */
#elif OS_SCENARIO == 6

static void scenario_start(void)
{
}

void AppRtos_TickExtra(void)
{
  static uint8_t level;

  level ^= 1U;
  if (level != 0U)
  {
    PROBE_ON(PLATFORM_PROBE_LOOP);
  }
  else
  {
    PROBE_OFF(PLATFORM_PROBE_LOOP);
  }
}

#else
#error "OS_SCENARIO: 1…6 (docs/lab_4/os-scenarios.md §1)"
#endif

void OsScenario_Start(void)
{
  printf("OS_SCENARIO n=%d log=%s tick_hz=%u\r\n", (int)OS_SCENARIO, OS_SCENARIO_NAME,
         (unsigned)configTICK_RATE_HZ);
  scenario_start();
}

#endif /* OS_SCENARIO */
