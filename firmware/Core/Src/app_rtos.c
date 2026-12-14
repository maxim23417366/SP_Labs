/**
  ******************************************************************************
  * @file    app_rtos.c
  * @brief   ЛР4 (K03): задачі FreeRTOS, шов App ↔ ОС, хуки ядра, run-time stats.
  *
  *          Задачі (статичні, docs/rtos-design.md §2; пріоритети й стеки —
  *          app_rtos_cfg.h): buttons 6, security 5, fsm 4, cmd 3, storage 3, env 2,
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

static StaticTask_t s_tcb_buttons;
static StaticTask_t s_tcb_security;
static StaticTask_t s_tcb_fsm;
static StaticTask_t s_tcb_cmd;
static StaticTask_t s_tcb_storage;
static StaticTask_t s_tcb_env;
static StaticTask_t s_tcb_logger;
static StaticTask_t s_tcb_camera;

static StackType_t s_stk_buttons[TBD_STACK_BUTTONS_WORDS] STACK_ALIGNED;
static StackType_t s_stk_security[TBD_STACK_SECURITY_WORDS] STACK_ALIGNED;
static StackType_t s_stk_fsm[TBD_STACK_FSM_WORDS] STACK_ALIGNED;
static StackType_t s_stk_cmd[TBD_STACK_CMD_WORDS] STACK_ALIGNED;
static StackType_t s_stk_storage[TBD_STACK_STORAGE_WORDS] STACK_ALIGNED;
static StackType_t s_stk_env[TBD_STACK_ENV_WORDS] STACK_ALIGNED;
static StackType_t s_stk_logger[TBD_STACK_LOGGER_WORDS] STACK_ALIGNED;
static StackType_t s_stk_camera[TBD_STACK_CAMERA_WORDS] STACK_ALIGNED;

static StaticTimer_t s_tmr_exit_buf;
static TimerHandle_t s_tmr_exit;

static StaticTimer_t s_tmr_keydeb_buf;
static TimerHandle_t s_tmr_keydeb;

/* Журнал у Flash (App_LogLock, storage.c): один м'ютекс на s_log для storage і cmd */
static StaticSemaphore_t s_log_mutex_buf;
static SemaphoreHandle_t s_log_mutex;

/* Задачі, яких будять через App_OsWake() */
static TaskHandle_t volatile s_wake_task[APP_TASK_COUNT];

/* cmd: не будиться через шов, але App_CaptureBegin() мусить знати її базовий пріоритет */
static TaskHandle_t volatile s_cmd_task;

/* Задачі, яких будять переривання EXTI (Platform_IrqWake) */
static TaskHandle_t volatile s_irq_buttons;
static TaskHandle_t volatile s_irq_security;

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
}

/* ---- ISR → задача (Platform_IrqWake, platform.h) --------------------------------- */

/* Викликається з EXTI (NVIC 5, не вище за configMAX_SYSCALL_INTERRUPT_PRIORITY), коли
 * мітку DWT (ev_mark) і чергу кнопок уже оновлено: лише біт сповіщення, жодної
 * логіки. Біт = номер джерела; задача забирає всі біти в xTaskNotifyWait. */
void Platform_IrqWake(platform_irq_src_t src)
{
  TaskHandle_t h;
  BaseType_t   woken = pdFALSE;

  /* Номер джерела поза діапазоном — помилка програми (D9); NULL до створення задач (EXTI міг
   * спрацювати до vTaskStartScheduler) — звичайна річ, пропуск без шуму */
  configASSERT((unsigned)src < (unsigned)PLATFORM_IRQ_COUNT);
  if ((unsigned)src >= (unsigned)PLATFORM_IRQ_COUNT)
  {
    return;
  }
  h = ((src == PLATFORM_IRQ_B1) || (src == PLATFORM_IRQ_KEY)) ? s_irq_buttons : s_irq_security;
  if (h != NULL)
  {
    (void)xTaskNotifyFromISR(h, (uint32_t)1U << (unsigned)src, eSetBits, &woken);
    portYIELD_FROM_ISR(woken);
  }
}

/* ---- Допоміжне ------------------------------------------------------------------ */

static TickType_t ms_ticks(uint32_t ms)
{
  return (TickType_t)platform_os_ticks(ms);   /* з округленням угору: 1–9 мс при 100 Гц ≠ 0 */
}

static TickType_t us_ticks(uint32_t us)
{
  return ms_ticks((us + 999U) / 1000U);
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

/* ---- Таймер EXIT_DELAY (§3.3) ----------------------------------------------------- */

/* Колбек лише будить fsm: рішення, чи відлік завершено, приймає SmartLock_FsmStep().
 * Таймер перезапускається за залишком, який знає FSM, тож зсув на 1 мс між тіком
 * HAL (TIM11) і тіком ОС (SysTick) нічого не ламає: недочекану мілісекунду FSM
 * відрахує новим залишком. */
static void exit_delay_cb(TimerHandle_t t)
{
  (void)t;
  App_OsWake(APP_TASK_FSM);
}

static TickType_t s_exit_target;   /* тік ОС, на який поставлено таймер */

/* D2: команди таймерам йдуть у чергу Tmr Svc (configTIMER_QUEUE_LENGTH); якщо вона повна,
 * xTimer*() повертає pdFAIL. Невдачі лічаться (AppRtos_TimerCommandFailures). Для fsm це не страшно:
 * s_exit_target лишається старим, тож наступний прохід повторить команду, а тим часом
 * fsm_task спить не довше за AppTasks_FsmWaitMs() — це залишок EXIT_DELAY, коли він менший за
 * страхувальний запас, тож FR-03 не вироджується в опитування. */
static volatile uint32_t s_timer_failures;

/* Лічать і fsm, і buttons — атомарно */
static void timer_failed(void)
{
  (void)__atomic_fetch_add(&s_timer_failures, 1U, __ATOMIC_RELAXED);
}

uint32_t AppRtos_TimerCommandFailures(void)
{
  return s_timer_failures;
}

static void exit_delay_sync(void)
{
  uint32_t rem = AppTasks_ExitDelayRemainingMs(Platform_Millis());

  if (rem != 0U)
  {
    TickType_t ticks  = ms_ticks(rem);
    TickType_t target = xTaskGetTickCount() + ticks;
    int32_t    diff   = (int32_t)(target - s_exit_target);

    /* Перезапуск лише коли таймер стоїть або залишок зсунувся більш ніж на 2 тіки:
     * кожна команда — перемикання на Tmr Svc (пр. 7) */
    if ((xTimerIsTimerActive(s_tmr_exit) == pdFALSE) || (diff > 2) || (diff < -2))
    {
      if (xTimerChangePeriod(s_tmr_exit, ticks, 0U) == pdPASS)
      {
        s_exit_target = target;
      }
      else
      {
        timer_failed();   /* s_exit_target не змінено: повтор у наступному проході */
      }
    }
  }
  else if (xTimerIsTimerActive(s_tmr_exit) != pdFALSE)
  {
    if (xTimerStop(s_tmr_exit, 0U) != pdPASS)
    {
      timer_failed();   /* застарілий таймер лише розбудить fsm: прохід нічого не змінить */
    }
  }
}

/* ---- Задачі ------------------------------------------------------------------------ */

/* fsm: подія в черзі (App_OsWake з SmartLock_PostEvent), таймер EXIT_DELAY або тайм-аут, який
 * обчислює App (AppTasks_FsmWaitMs): залишок EXIT_DELAY, дедлайни camera link, інакше довгий
 * страхувальний запас. Рішення тут не приймаються — лише виконуються. */
static void fsm_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    (void)AppTasks_FsmPass();
    exit_delay_sync();
    (void)ulTaskNotifyTake(pdTRUE, ms_ticks(AppTasks_FsmWaitMs(Platform_Millis())));
  }
}

/* ---- Таймер антидребезгу кнопок (K06, issue #54) --------------------------------- */

/* Біт сповіщення від таймера: старший, поза номерами джерел EXTI (platform_irq_src_t) */
#define KEYDEB_NOTIFY_BIT   ((uint32_t)1U << 31)

/* Колбек (Tmr Svc) лише будить buttons: чи дозрів антидребезг або тайм-аут коду,
 * вирішує SmartLock_ButtonsPoll() за часом. */
static void keydeb_cb(TimerHandle_t t)
{
  (void)t;
  if (s_irq_buttons != NULL)
  {
    (void)xTaskNotify(s_irq_buttons, KEYDEB_NOTIFY_BIT, eSetBits);
  }
}

static TickType_t s_keydeb_target;   /* тік ОС, на який поставлено таймер */

/* Один таймер на найближчий дедлайн з AppTasks_ButtonsNextDueMs (антидребезг п'яти кнопок і
 * тайм-аут коду), так само, як exit_delay_sync для FSM. Недочекану мілісекунду (розбіжність
 * тіків HAL і ОС) наступний прохід відрахує новим залишком. Повертає, скільки buttons чекати
 * сповіщення: portMAX_DELAY, коли дедлайн веде таймер (або дедлайнів немає), і сам дедлайн,
 * коли команду таймеру не прийнято (D2): інакше антидребезг, що дозріває, зависнув би до наступного
 * фронту EXTI. */
static TickType_t keydeb_sync(void)
{
  uint32_t due = AppTasks_ButtonsNextDueMs(Platform_Millis());

  if (due != 0U)
  {
    TickType_t ticks  = ms_ticks(due);
    TickType_t target = xTaskGetTickCount() + ticks;
    int32_t    diff   = (int32_t)(target - s_keydeb_target);

    /* Перезапуск лише коли таймер стоїть або дедлайн зсунувся більш ніж на 2 тіки:
     * кожна команда — перемикання на Tmr Svc (пр. 7) */
    if ((xTimerIsTimerActive(s_tmr_keydeb) == pdFALSE) || (diff > 2) || (diff < -2))
    {
      if (xTimerChangePeriod(s_tmr_keydeb, ticks, 0U) != pdPASS)
      {
        timer_failed();
        return ticks;   /* s_keydeb_target не змінено: наступний прохід повторить команду */
      }
      s_keydeb_target = target;
    }
  }
  else if (xTimerIsTimerActive(s_tmr_keydeb) != pdFALSE)
  {
    if (xTimerStop(s_tmr_keydeb, 0U) != pdPASS)
    {
      timer_failed();   /* застарілий таймер лише розбудить buttons: прохід нічого не змінить */
    }
  }
  return portMAX_DELAY;
}

/* buttons: без періоду. Спить, поки не прийде біт від EXTI (B1, кнопки коду) або від
 * таймера антидребезгу / тайм-ауту коду; після кожного проходу таймер переставляється
 * на найближчий дедлайн. Втрачених натискань замість джитера: докладніше — §3.3. */
static void buttons_task(void *arg)
{
  uint32_t bits;

  (void)arg;
  for (;;)
  {
    (void)AppTasks_ButtonsPass();
    (void)xTaskNotifyWait(0U, UINT32_MAX, &bits, keydeb_sync());
  }
}

/* security: повний прохід (геркон, MPU) — на сітці 20 мс від абсолютного часу, без «боргу»; раніше,
 * на біти EXTI (PIR, MPU_INT), — лише прохід по фронтах (AppTasks_SecurityEdgePass: без I2C і
 * без антидребезгу). Арифметику періоду дає App (AppPeriod_*, перевірена хостовими тестами,
 * зокрема обгортання тіків). Після затяжного проходу (він сам зайняв ≥ період) очікування —
 * щонайменше 1 тік, щоб задачі нижчих пріоритетів не голодували. */
static void security_task(void *arg)
{
  uint32_t     bits;
  uint32_t     floor_ticks = 0U;
  app_period_t period;

  (void)arg;
  AppPeriod_Init(&period, xTaskGetTickCount(), us_ticks(TBD_PERIOD_SECURITY_US));
  for (;;)
  {
    (void)xTaskNotifyWait(0U, UINT32_MAX, &bits,
                          AppPeriod_Wait(&period, xTaskGetTickCount(), floor_ticks));

    if (AppPeriod_Due(&period, xTaskGetTickCount(), 0U))
    {
      (void)AppTasks_SecurityPass();
      floor_ticks = 1U;
    }
    else
    {
      (void)AppTasks_SecurityEdgePass();
      floor_ticks = 0U;
    }
  }
}

/* env: прокидається кожні TBD_ENV_WAKE_MS (1 с) — нагляд за MPU-6050 і I2C, який у ЛР3
 * робив App_Loop() раз на TBD_MPU_RETRY_MS. DHT11 + BMP180 (раз на 2 с, перший прохід — через
 * період, як у ЛР3) у цьому ж проході вирішує App: AppTasks_EnvPass().
 * K04 (С3): чекає на сповіщенні з тайм-аутом «до сітки», а не xTaskDelayUntil. Прохід, що потрапив
 * у вікно зйомки, App відкладає, а CaptureGate_End() будить env (App_OsWake(APP_TASK_ENV)) — на
 * серії зйомок підряд сітка в 90 % випадків влучає у вікно, і без пробудження нагляд за I2C /
 * DHT11 / BMP180 зникав би на хвилини. Сітка без «боргу» (AppPeriod_*): після затяжного вікна — один
 * прохід, а не наздоганяння пропущених. Зайвий прохід на пробудженні безпечний: DHT11 / BMP180 мають
 * власний період у App, App_SensorService — свій мінімальний інтервал. */
static void env_task(void *arg)
{
  app_period_t period;

  (void)arg;
  AppPeriod_Init(&period, (uint32_t)xTaskGetTickCount(), (uint32_t)ms_ticks(TBD_ENV_WAKE_MS));
  for (;;)
  {
    (void)ulTaskNotifyTake(pdTRUE,
                           (TickType_t)AppPeriod_Wait(&period, (uint32_t)xTaskGetTickCount(), 1U));
    (void)AppPeriod_Due(&period, (uint32_t)xTaskGetTickCount(), 0U);
    (void)AppTasks_EnvPass();
  }
}

/* storage: запис у FIFO журналу (App_OsWake) або страхувальний тайм-аут. Поки FIFO
 * не порожня — без очікування: одна порція за прохід, як у ЛР3 */
static void storage_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    (void)AppTasks_StoragePass();
    if (!AppTasks_StoragePending())
    {
      (void)ulTaskNotifyTake(pdTRUE, ms_ticks(TBD_STORAGE_POLL_MS));
    }
  }
}

/* cmd: DMA / IDLE UART будять її в Platform_UartRxWait() (H03). Прохід бере до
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
    if (n >= TBD_CMD_PASSES_PER_WAKE)
    {
      vTaskDelay(1U);
    }
  }
}

/* logger: сповіщення від Evt_Log або тайм-аут. Після проходу з роботою (друк EVT,
 * рядок кадру) чекає лише один тік: друк порціями не повинен розтягуватись до 10 мс
 * на порцію */
static void logger_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    bool did = AppTasks_LoggerPass();

    (void)ulTaskNotifyTake(pdTRUE, did ? (TickType_t)1U : ms_ticks(TBD_LOGGER_PERIOD_MS));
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

  /* Початковий період таймерів лише для створення (має бути ≠ 0): перед кожним запуском
   * його задає xTimerChangePeriod() за залишком, який знає App */
  s_tmr_exit = xTimerCreateStatic("tmrExitDelay", ms_ticks(TBD_FSM_POLL_MS), pdFALSE, NULL,
                                  exit_delay_cb, &s_tmr_exit_buf);
  configASSERT(s_tmr_exit != NULL);
  s_tmr_keydeb = xTimerCreateStatic("tmrKeyDeb", ms_ticks(TBD_FSM_POLL_MS), pdFALSE, NULL,
                                    keydeb_cb, &s_tmr_keydeb_buf);
  configASSERT(s_tmr_keydeb != NULL);

  CREATE(buttons_task,  "buttons",  TBD_STACK_BUTTONS_WORDS,  PRIO_BUTTONS,  s_stk_buttons,  &s_tcb_buttons,  &s_irq_buttons);
  CREATE(security_task, "security", TBD_STACK_SECURITY_WORDS, PRIO_SECURITY, s_stk_security, &s_tcb_security, &s_irq_security);
  CREATE(fsm_task,      "fsm",      TBD_STACK_FSM_WORDS,      PRIO_FSM,      s_stk_fsm,      &s_tcb_fsm,      &s_wake_task[APP_TASK_FSM]);
  CREATE(cmd_task,      "cmd",      TBD_STACK_CMD_WORDS,      PRIO_CMD,      s_stk_cmd,      &s_tcb_cmd,      &s_cmd_task);
  CREATE(storage_task,  "storage",  TBD_STACK_STORAGE_WORDS,  PRIO_STORAGE,  s_stk_storage,  &s_tcb_storage,  &s_wake_task[APP_TASK_STORAGE]);
  CREATE(env_task,      "env",      TBD_STACK_ENV_WORDS,      PRIO_ENV,      s_stk_env,      &s_tcb_env,      &s_wake_task[APP_TASK_ENV]);
  CREATE(logger_task,   "logger",   TBD_STACK_LOGGER_WORDS,   PRIO_LOGGER,   s_stk_logger,   &s_tcb_logger,   &s_wake_task[APP_TASK_LOGGER]);
  CREATE(camera_task,   "camera",   TBD_STACK_CAMERA_WORDS,   PRIO_CAMERA,   s_stk_camera,   &s_tcb_camera,   &s_wake_task[APP_TASK_CAMERA]);

  /* D9: усі, кого будять через шов і EXTI, створено: порожній вказівник після старту ядра
   * означав би мовчки втрачені пробудження */
  for (unsigned i = 0U; i < (unsigned)APP_TASK_COUNT; i++)
  {
    configASSERT(s_wake_task[i] != NULL);
  }
  configASSERT(s_cmd_task != NULL);
  configASSERT(s_irq_buttons != NULL);
  configASSERT(s_irq_security != NULL);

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
