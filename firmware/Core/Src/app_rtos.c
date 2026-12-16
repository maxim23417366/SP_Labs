/**
  ******************************************************************************
  * @file    app_rtos.c
  * @brief   ЛР4 (K03): задачі FreeRTOS, шов App ↔ ОС, хуки ядра, run-time stats.
  *
  *          Задачі (статичні, docs/rtos-design.md §2; пріоритети й стеки —
  *          app_rtos_cfg.h): cmd 3, env 2, logger 2, camera 1 (ЛР5: fsm, storage, buttons, security — AO),
  *          logger 2, camera 1. Тіло кожної — цикл «чекати подію або тайм-аут →
  *          прохід AppTasks_*Pass()»; уся логіка лишається в App/.
  *
  *          Шов App ↔ ОС (App/app_os.h): критичні секції навколо спільних кілець і
  *          сповіщення задач після того, як їм покладено роботу. Це реалізація
  *          qFsm / qJournal з §3.1: копія в кільце, відправлення без очікування,
  *          лічильник відкинутих, споживач спить у ulTaskNotifyTake.
  *
  *          Рішення про час (скільки спати fsm, період security, дедлайни кнопок) приймає App:
  *          AppTasks_FsmWaitMs, AppPeriod_*, AppTasks_ButtonsNextDueMs — тут вони лише виконуються.
  *          Журнал у Flash ділять storage і cmd через м'ютекс App_LogLock (правки за рев'ю C1).
  *
  *          Точки розширення (слабкі, порожні): OsScenario_Start() — H05, перед
  *          стартом планувальника; AppRtos_TickExtra() — M02 / H05, у хуку тіку.
  *
  *          Хуки виводять «FATAL …» прямо в регістри USART2 з вимкненими перериваннями:
  *          система вже зламана, тому без printf, HAL і м'ютекса UART.
  ******************************************************************************
  */
#include "app_rtos.h"
#include "bsp.h"
#include "console_bridge.h"

#include "main.h"
#include "app.h"
#include "app_config.h"
#include "app_os.h"
#include "app_rtos_cfg.h"
#include "app_tasks.h"
#include "capture_gate.h"
#include "platform.h"
#include "platform_os.h"   /* лише platform_os_ticks(): мс → тіки з округленням угору (єдиний вхід) */

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "timers.h"

#include <stdint.h>
#include <stdio.h>

/* ---- Об'єкти ядра: усе статичне (rtos-design.md §1, п. 5) ---------------------- */

#define STACK_ALIGNED   __attribute__((aligned(8)))

static StaticTask_t s_tcb_cmd;
static StaticTask_t s_tcb_camera;

static StackType_t s_stk_cmd[TBD_STACK_CMD_WORDS] STACK_ALIGNED;
static StackType_t s_stk_camera[TBD_STACK_CAMERA_WORDS] STACK_ALIGNED;



/* Журнал у Flash (App_LogLock, storage.c): один м'ютекс на s_log для storage і cmd */
static StaticSemaphore_t s_log_mutex_buf;
static SemaphoreHandle_t s_log_mutex;

/* Задачі, яких будять через App_OsWake() */
static TaskHandle_t volatile s_wake_task[APP_TASK_COUNT];

/* cmd: не будиться через шов, але App_CaptureBegin() мусить знати її базовий пріоритет */
static TaskHandle_t volatile s_cmd_task;


/* ---- Шов App ↔ ОС (app_os.h) ---------------------------------------------------- */

/* До старту планувальника працює один потік (App_Init), секція не потрібна. Не
 * лише RUNNING: призупинений планувальник теж не «не стартував», а вхід і вихід
 * мусять бути парні. Критична секція до vTaskStartScheduler() була б небезпечною:
 * лічильник вкладень порту ще не обнулено, і BASEPRI лишився б піднятим. */
static bool os_started(void)
{
  return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

void App_CriticalEnter(void)
{
  if (os_started())
  {
    taskENTER_CRITICAL();
  }
}

void App_CriticalExit(void)
{
  if (os_started())
  {
    taskEXIT_CRITICAL();
  }
}

/* Довга блокування журналу (app_os.h). Береться лише коли планувальник працює: до старту
 * (App_Init → Storage_Init) і при призупиненому планувальнику один потік, блокуватись
 * нема на що і не можна. Віддається лише тією задачею, що тримає, — як platform_os_unlock(). */
void App_LogLock(void)
{
  if ((s_log_mutex != NULL) && (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING))
  {
    (void)xSemaphoreTake(s_log_mutex, portMAX_DELAY);
  }
}

void App_LogUnlock(void)
{
  if ((s_log_mutex != NULL) && (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) &&
      (xSemaphoreGetMutexHolder(s_log_mutex) == xTaskGetCurrentTaskHandle()))
  {
    (void)xSemaphoreGive(s_log_mutex);
  }
}

void App_OsWake(app_os_task_t t)
{
  TaskHandle_t h;

  /* Номер поза enum — помилка програми, а не стан гонки: зупинитись одразу (D9) */
  configASSERT((unsigned)t < (unsigned)APP_TASK_COUNT);
  if ((unsigned)t >= (unsigned)APP_TASK_COUNT)
  {
    return;
  }
  h = s_wake_task[t];

  /* До старту планувальника (App_Init) задач ще немає — нікого будити, мовчки. Після старту
   * порожній вказівник був би дірою в створенні задач: AppRtos_Start() це перевіряє. */
  if ((h != NULL) && os_started())
  {
    if (t == APP_TASK_CAMERA)
    {
      /* camera чекає на власному індексі (K04): без зміни значення — лише розбудити */
      (void)xTaskNotifyIndexed(h, CAMERA_NOTIFY_INDEX, 0U, eNoAction);
    }
    else
    {
      /* Лічильник сповіщень: виклик до очікування не губиться, зайві — безпечні */
      (void)xTaskNotifyGive(h);
    }
  }
}

/* K04: запит кадру. ID тривоги летить у сповіщенні camera без перезапису: якщо попереднє ще не
 * забрано, задача й так прокинеться, а що саме знімати, каже слот у camera.c (єдине джерело
 * правди), тож відмова xTaskNotifyIndexed нічого не губить. Решта задач — як App_OsWake(). */
void App_OsWakeArg(app_os_task_t t, uint32_t arg)
{
  if (t != APP_TASK_CAMERA)
  {
    App_OsWake(t);
    return;
  }
  if ((s_wake_task[t] != NULL) && os_started())
  {
    (void)xTaskNotifyIndexed(s_wake_task[t], CAMERA_NOTIFY_INDEX, arg, eSetValueWithoutOverwrite);
  }
}

const char *App_LoopName(void)
{
  return "freertos";
}

/* ---- Вікно зйомки кадру (K04, capture_gate.h) -------------------------------------- */

/* K04 (Д5): індекс сповіщень camera має існувати в масиві задач — інакше xTaskNotifyIndexed
 * спрацював би як configASSERT уже під час роботи, а не при збірці */
_Static_assert(PRIO_CAMERA_CAPTURE < configMAX_PRIORITIES,
               "PRIO_CAMERA_CAPTURE має бути меншим за configMAX_PRIORITIES");
_Static_assert(CAMERA_NOTIFY_INDEX < configTASK_NOTIFICATION_ARRAY_ENTRIES,
               "CAMERA_NOTIFY_INDEX має бути меншим за configTASK_NOTIFICATION_ARRAY_ENTRIES");

static UBaseType_t s_cap_base;   /* БАЗОВИЙ пріоритет тієї, що знімає (PRIO_CAMERA або PRIO_CMD) */
static bool        s_cap_boosted;
static uint32_t    s_cap_cyc0;   /* DWT на початку вікна */
static uint32_t    s_cap_os0;    /* тік ОС (xTaskGetTickCount) на початку вікна */
static uint32_t    s_cap_hal0;   /* тік HAL (Platform_Millis) на початку вікна */
#if SL_CAPTURE_TICKCHECK
static uint32_t    s_cap_os_win;     /* догнано за поточне вікно (по лініях + у End) */
static uint32_t    s_cap_hal_win;
static uint32_t    s_cap_os_total;   /* накопичено догнаних тіків ОС за всі вікна */
static uint32_t    s_cap_hal_total;
#endif

/* Тік HAL (TIM11 → HAL_IncTick) під PRIMASK камери губиться так само, як SysTick: прапорець
 * переривання один. Догнати n тіків: HAL_IncTick() — це uwTick += uwTickFreq, а TIM11 (пріоритет 4)
 * теж пише uwTick, тож цикл — під вимкненими перериваннями (n ≲ 130, кілька мкс). */
static void hal_tick_catch_up(uint32_t n)
{
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  while (n-- != 0U)
  {
    HAL_IncTick();
  }
  if (primask == 0U)
  {
    __enable_irq();
  }
}

/* Пара (DWT, тік ОС, тік HAL) в одну мить: під критичною секцією SysTick не втрутиться між
 * читаннями (TIM11 може — це ±1 мс, яку округлення поглинає) */
static void cap_sample(uint32_t *cyc, uint32_t *os, uint32_t *hal)
{
  taskENTER_CRITICAL();
  *cyc = Platform_Cycles();
  *os  = (uint32_t)xTaskGetTickCount();
  *hal = HAL_GetTick();
  taskEXIT_CRITICAL();
}

/* Догнати тіки HAL і ОС до часу за DWT (capture_gate.h, CaptureGate_LostTicks). Лічильники ВЖЕ
 * містять раніше догнане, тож формула та сама на кожній лінії й у End — різниця «має бути мінус
 * порахуто» не накопичує похибки, а лишається в межах ±1 тіка. Спершу HAL: задачі, що
 * прокинуться від тіків ОС, одразу читають Platform_Millis(). xTaskCatchUpTicks() кличемо із
 * задачі, не з призупиненого планувальника (вимога API). Повертає DWT кінця. */
static uint32_t cap_catch_up(uint32_t *os_lost_out, uint32_t *hal_lost_out, uint32_t *os_cnt,
                             uint32_t *hal_cnt)
{
  uint32_t cyc1;
  uint32_t os1;
  uint32_t hal1;
  uint32_t os_lost;
  uint32_t hal_lost;

  cap_sample(&cyc1, &os1, &hal1);
  os_lost  = CaptureGate_LostTicks(s_cap_cyc0, cyc1, Platform_CpuHz(), (uint32_t)configTICK_RATE_HZ,
                                   s_cap_os0, os1);
  hal_lost = CaptureGate_LostTicks(s_cap_cyc0, cyc1, Platform_CpuHz(), 1000U, s_cap_hal0, hal1);
  if (hal_lost != 0U)
  {
    hal_tick_catch_up(hal_lost);
  }
  if (os_lost != 0U)
  {
    (void)xTaskCatchUpTicks((TickType_t)os_lost);
  }
  *os_lost_out  = os_lost;
  *hal_lost_out = hal_lost;
  *os_cnt  = os1;
  *hal_cnt = hal1;
  return cyc1;
}

/* Базовий пріоритет задачі, що відкриває вікно: camera (кадр тривоги) або cmd (CAM TEST). Не
 * uxTaskPriorityGet(): під час Begin задача може тримати м'ютекс (UART, I2C), на якому чекає
 * вища, і тоді вона має УСПАДКОВАНИЙ пріоритет — повернення «збереженого» зробило б його
 * базовим назавжди (К04, Питання 1). 0 — інша задача, її не піднімаємо. */
static UBaseType_t cap_base_priority(void)
{
  TaskHandle_t cur = xTaskGetCurrentTaskHandle();

  if (cur == s_wake_task[APP_TASK_CAMERA])
  {
    return (UBaseType_t)PRIO_CAMERA;
  }
  if (cur == s_cmd_task)
  {
    return (UBaseType_t)PRIO_CMD;
  }
  return 0U;
}

/* Піднімає пріоритет задачі, що читає лінії, до PRIO_CAMERA_CAPTURE (рівень fsm). Прапорець
 * «вікно відкрите» зупиняє проходи, які ще не почалися; піднятий пріоритет зупиняє ті, що
 * ВЖЕ почалися і сплять (BMP180, очікування Flash, м'ютекс UART): без нього вони прокинулись би
 * посеред кадру й витіснили б camera між лініями на довше за ≈ 6,7 мс. Вікно відкриває або
 * camera (кадр тривоги), або cmd (CAM TEST) — повертаємо їхній базовий пріоритет. Знімає лише
 * одна задача за раз (CamTest_BusyEnter), тож статичних змінних досить. */
void App_CaptureBegin(void)
{
  if (!os_started())
  {
    return;
  }
  cap_sample(&s_cap_cyc0, &s_cap_os0, &s_cap_hal0);
#if SL_CAPTURE_TICKCHECK
  s_cap_os_win  = 0U;
  s_cap_hal_win = 0U;
#endif
  s_cap_base    = cap_base_priority();
  s_cap_boosted = (s_cap_base != 0U) && (s_cap_base < (UBaseType_t)PRIO_CAMERA_CAPTURE);
  if (s_cap_boosted)
  {
    vTaskPrioritySet(NULL, (UBaseType_t)PRIO_CAMERA_CAPTURE);
  }
  BSP_CaptureWindow(true);   /* ЛР5 (H05): уже з піднятим пріоритетом — читання ліній не чекає Env */
}

/* Проміжок між лініями (K04, С4 + С5). Спершу тіки: після кожної лінії відставання HAL і ОС не
 * більше однієї маски (≈ 1,7 мс), а не ≈ 85 мс до кінця вікна — мітки часу, взяті у вікні
 * (фронт кнопки, t_ms журналу), і відносні таймери (антидебаунс 20 мс, tmrKeyDeb) не стискаються
 * на «стрибку» в End. Тоді сон до наступної лінії (нижче): у цей час працюють buttons, security,
 * fsm і решта, а камера — найвища — прокидається раніше за HREF і їх витісняє. */
void App_CaptureLineGap(uint32_t next_line_us)
{
  const uint32_t tick_us = 1000000U / (uint32_t)configTICK_RATE_HZ;
  uint32_t os_lost;
  uint32_t hal_lost;
  uint32_t os_cnt;
  uint32_t hal_cnt;

  if (!os_started())
  {
    return;
  }
  (void)cap_catch_up(&os_lost, &hal_lost, &os_cnt, &hal_cnt);
#if SL_CAPTURE_TICKCHECK
  s_cap_os_win  += os_lost;
  s_cap_hal_win += hal_lost;
#endif
  /* K04 (short_frame): камера на найвищому пріоритеті сама віддає проміжок іншим задачам і сама
   * повертається вчасно. vTaskDelay(n) будить через (n − 1 … n] тіків, тож n × тік ≤ час до лінії
   * мінус запас — прокинемось не пізніше ніж за TBD_CAPTURE_WAKE_MARGIN_US до HREF і того, хто
   * в цей момент працює, витіснимо. Оцінки немає (перша лінія) або проміжок коротший за тік —
   * не спимо, лише taskYIELD() (рівний пріоритет — Tmr Svc). */
  if (next_line_us > (TBD_CAPTURE_WAKE_MARGIN_US + tick_us))
  {
    vTaskDelay((TickType_t)((next_line_us - TBD_CAPTURE_WAKE_MARGIN_US) / tick_us));
  }
  else
  {
    taskYIELD();
  }
}

/* Кінець вікна: остаточна звірка тіків (рядок кадру після останньої лінії і гасіння), потім
 * повернути базовий пріоритет. Тіки догонимо до повернення пріоритету: тіки, що не мали
 * пройти, не зачепляють задач нижче за рівень зйомки. */
void App_CaptureEnd(void)
{
  uint32_t cyc1;
  uint32_t os_lost;
  uint32_t hal_lost;
  uint32_t os_cnt;
  uint32_t hal_cnt;

  if (!os_started())
  {
    return;
  }
  cyc1 = cap_catch_up(&os_lost, &hal_lost, &os_cnt, &hal_cnt);
  if (s_cap_boosted)
  {
    vTaskPrioritySet(NULL, s_cap_base);
  }
  s_cap_boosted = false;

#if SL_CAPTURE_TICKCHECK
  /* Стенд (K04): скільки тіків втратила зйомка і скільки догнали. Лише в окремих прогонах —
   * формат логів ЛР3 не змінюється. dwt_ms — за DWT; os_ticks / hal_ms — лічильники ПІСЛЯ догону
   * (мусять збігатись з dwt_ms ±2); os_lost / hal_lost — догнано за вікно (по лініях і в End),
   * os_end / hal_end — з них у End (≲ 2 — по-лінійний догон працює), *_total — за всі вікна. */
  s_cap_os_win   += os_lost;
  s_cap_hal_win  += hal_lost;
  s_cap_os_total  += s_cap_os_win;
  s_cap_hal_total += s_cap_hal_win;
  printf("CAM,tickcheck,dwt_ms=%lu,os_ticks=%lu,hal_ms=%lu,os_lost=%lu,hal_lost=%lu,os_end=%lu,"
         "hal_end=%lu,os_total=%lu,hal_total=%lu\r\n",
         (unsigned long)(((uint64_t)(uint32_t)(cyc1 - s_cap_cyc0) * 1000U) / Platform_CpuHz()),
         (unsigned long)((os_cnt - s_cap_os0) + os_lost),
         (unsigned long)((hal_cnt - s_cap_hal0) + hal_lost), (unsigned long)s_cap_os_win,
         (unsigned long)s_cap_hal_win, (unsigned long)os_lost, (unsigned long)hal_lost,
         (unsigned long)s_cap_os_total, (unsigned long)s_cap_hal_total);
#else
  (void)cyc1;
#endif
  BSP_CaptureWindow(false);
}

/* ЛР5 (K04): Platform_IrqWake (EXTI → AO Buttons / Security) — у bsp.c */

/* ---- Допоміжне ------------------------------------------------------------------ */

static TickType_t ms_ticks(uint32_t ms)
{
  return (TickType_t)platform_os_ticks(ms);   /* з округленням угору: 1–9 мс при 100 Гц ≠ 0 */
}

/* ---- Слабкі точки розширення ------------------------------------------------------ */

/* H05: сценарії ОС (інші пріоритети, додаткові задачі тесту) — у власному файлі.
 * Викликається після створення всіх об'єктів і до vTaskStartScheduler(). */
__attribute__((weak)) void OsScenario_Start(void)
{
}

/* M02 / H05: імпульс тіку на PB0, трасування. Викликається з vApplicationTickHook()
 * (ISR SysTick, NVIC 15): без API ядра, лише короткі дії над регістрами. */
__attribute__((weak)) void AppRtos_TickExtra(void)
{
}

/* D2 (ЛР4): невдачі команд програмним таймерам. ЛР5: таймерів tmrExitDelay (K03) і tmrKeyDeb (K04)
 * немає — дедлайни ведуть часові події AO Lock і Buttons, тож лічильник лишається 0 */
uint32_t AppRtos_TimerCommandFailures(void)
{
  return 0U;
}

/* ---- Задачі ------------------------------------------------------------------------ */

/* ЛР5 (K03): задачі fsm немає — машину станів замка виконує AO Lock (App/ao/ao_lock.c) */

/* ЛР5 (K04): задач buttons і security, таймера tmrKeyDeb немає — AO Buttons і Security
 * (App/ao/ao_buttons.c, ao_security.c) */

/* ЛР5 (H04): UART належить AO Console. cmd виконує лише команди, які Console їй доручила, по
 * одній (console_bridge.c); зникає в K06. Решта коментаря — ЛР4.
 * cmd: DMA / IDLE UART будять її в Platform_UartRxWait() (H03). Прохід бере до
 * UART_RX_PER_PASS символів, тож, поки є байти, проходи йдуть підряд — але не більше
 * TBD_CMD_PASSES_PER_WAKE за одне прокидання (D6): потік швидший за розбір не повинен лишати
 * без процесора env / logger / camera. taskYIELD() віддав би лише задачам рівного пріоритету,
 * тому після ліміту — пауза в один тік, щоб нижчі задачі точно отримали CPU. */
static void cmd_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    unsigned n = 0U;

    Platform_UartRxWait(TBD_CMD_POLL_MS);
    while ((n < TBD_CMD_PASSES_PER_WAKE) && AppTasks_CmdPass())
    {
      n++;
    }
    ConsoleBridge_CmdPassDone();
    AppTasks_SensorServicePass();   /* ЛР5 (H05): робила задача env; до K04 */
    if (n >= TBD_CMD_PASSES_PER_WAKE)
    {
      vTaskDelay(1U);
    }
  }
}

/* camera (K04): найнижчий пріоритет, без періоду. Спить на власному індексі сповіщень
 * (CAMERA_NOTIFY_INDEX): fsm будить її з ID тривоги (SmartLock_CameraRequest → App_OsWakeArg),
 * кінець команди CAM … або експорту — без числа. Тайм-аут дає App (AppTasks_CameraWaitMs):
 * короткий повтор, поки запит прийнято, а кадр відкладено, інакше довгий страхувальний запас.
 * Захоплення кадру відкриває вікно зйомки (App_CaptureBegin / End), а запис у W25Q64 іде вже
 * поза ним сторінками: кожну операцію w25q64 тримає mSpi окремо (H02). Після затяжного проходу
 * пріоритет уже повернуто, тож задачі нижчих пріоритетів не голодують і без паузи тут. */
static void camera_task(void *arg)
{
  uint32_t value;

  (void)arg;
  for (;;)
  {
    (void)AppTasks_CameraPass();
    (void)xTaskNotifyWaitIndexed(CAMERA_NOTIFY_INDEX, 0U, UINT32_MAX, &value,
                                 ms_ticks(AppTasks_CameraWaitMs()));
  }
}

#define CREATE(fn, name, words, prio, stk, tcb, slot)                                         \
  do                                                                                          \
  {                                                                                           \
    TaskHandle_t h_ = xTaskCreateStatic((fn), (name), (words), NULL, (prio), (stk), (tcb));  \
    configASSERT(h_ != NULL);                                                                 \
    if ((slot) != NULL)                                                                       \
    {                                                                                         \
      *(slot) = h_;                                                                           \
    }                                                                                         \
  } while (0)

void AppRtos_Start(void)
{
  s_log_mutex = xSemaphoreCreateMutexStatic(&s_log_mutex_buf);
  configASSERT(s_log_mutex != NULL);

  CREATE(cmd_task,      "cmd",      TBD_STACK_CMD_WORDS,      PRIO_CMD,      s_stk_cmd,      &s_tcb_cmd,      &s_cmd_task);
  CREATE(camera_task,   "camera",   TBD_STACK_CAMERA_WORDS,   PRIO_CAMERA,   s_stk_camera,   &s_tcb_camera,   &s_wake_task[APP_TASK_CAMERA]);

  /* D9: усі, кого будять через шов і EXTI, створено: порожній вказівник після старту ядра
   * означав би мовчки втрачені пробудження */
  for (unsigned i = 0U; i < (unsigned)APP_TASK_COUNT; i++)
  {
    /* ЛР5 (H03–H05, K03): задач storage, logger, env і fsm немає — їхню роботу роблять AO */
    configASSERT((s_wake_task[i] != NULL) || (i == (unsigned)APP_TASK_STORAGE) ||
                 (i == (unsigned)APP_TASK_LOGGER) || (i == (unsigned)APP_TASK_ENV) ||
                 (i == (unsigned)APP_TASK_FSM));
  }
  configASSERT(s_cmd_task != NULL);

  OsScenario_Start();

  /* ЛР5 (K02): планувальник запускає QF_run() (bsp.c) після старту AO */
}

/* ---- Лічильник run-time stats: DWT, розширений до 64 біт ---------------------- */

static volatile uint32_t s_rt_hi;     /* кількість переповнень CYCCNT */
static volatile uint32_t s_rt_last;   /* CYCCNT на попередньому тіку */

void AppRtos_RunTimeInit(void)
{
  /* DWT уже ввімкнено в Platform_IoInit() (App_Init); тут лише точка відліку */
  s_rt_hi   = 0U;
  s_rt_last = DWT->CYCCNT;
}

uint64_t AppRtos_RunTimeCounter(void)
{
  uint32_t hi;
  uint32_t last;
  uint32_t now;

  /* Тік може змінити s_rt_hi посеред читання — тоді прочитати ще раз */
  do
  {
    hi   = s_rt_hi;
    last = s_rt_last;
    now  = DWT->CYCCNT;
  } while (hi != s_rt_hi);

  if (now < last)
  {
    hi++;   /* переповнення сталося після останнього тіку */
  }
  return ((uint64_t)hi << 32) | now;
}

/* Тік 1 мс, переповнення CYCCNT — раз на 44,7 с: жодне не пропускається */
void vApplicationTickHook(void)
{
  uint32_t now = DWT->CYCCNT;

  if (now < s_rt_last)
  {
    s_rt_hi++;
  }
  s_rt_last = now;

  BSP_TickHook();        /* ЛР5 (K02): часові події QP (QTIMEEVT_TICK_FROM_ISR), bsp.c */
  AppRtos_TickExtra();   /* M02 / H05 (слабка, порожня) */
}

/* ---- FATAL: вивід без переривань, HAL і printf ------------------------------- */

static void fatal_putc(char c)
{
  while ((USART2->SR & USART_SR_TXE) == 0U)
  {
  }
  USART2->DR = (uint8_t)c;
}

void AppRtos_FatalPuts(const char *s)
{
  while (*s != '\0')
  {
    fatal_putc(*s++);
  }
}

void AppRtos_FatalPutu(unsigned v)
{
  char buf[10];
  int  n = 0;

  do
  {
    buf[n++] = (char)('0' + (v % 10U));
    v /= 10U;
  } while ((v != 0U) && (n < (int)sizeof buf));
  while (n > 0)
  {
    fatal_putc(buf[--n]);
  }
}

void AppRtos_FatalFlush(void)
{
  while ((USART2->SR & USART_SR_TC) == 0U)
  {
  }
}

static void fatal_halt(void)
{
  AppRtos_FatalFlush();
  for (;;)
  {
  }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
  (void)task;
  __disable_irq();
  AppRtos_FatalPuts("\r\nFATAL stack_overflow task=");
  AppRtos_FatalPuts((name != NULL) ? name : "?");
  AppRtos_FatalPuts("\r\n");
  fatal_halt();
}

void vApplicationMallocFailedHook(void)
{
  __disable_irq();
  AppRtos_FatalPuts("\r\nFATAL malloc_failed free=");
  AppRtos_FatalPutu((unsigned)xPortGetFreeHeapSize());
  AppRtos_FatalPuts("\r\n");
  fatal_halt();
}

void AppRtos_AssertFailed(const char *file, int line)
{
  __disable_irq();
  AppRtos_FatalPuts("\r\nFATAL assert file=");
  AppRtos_FatalPuts((file != NULL) ? file : "?");
  AppRtos_FatalPuts(" line=");
  AppRtos_FatalPutu((unsigned)line);
  AppRtos_FatalPuts("\r\n");
  fatal_halt();
}
