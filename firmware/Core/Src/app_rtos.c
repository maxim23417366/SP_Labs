/**
  ******************************************************************************
  * @file    app_rtos.c
  * @brief   Шов App ↔ FreeRTOS, вікно зйомки, хуки ядра, run-time stats.
  *
  *          ЛР4 (K03) тут створювались задачі cmd, env, logger, camera, fsm, storage,
  *          buttons, security. ЛР5 (K06): прикладних задач немає — лише задачі AO
  *          (bsp.c, QActive_start), IDLE і задачі сценаріїв ОС (H05, OS_SCENARIO).
  *          Лишилися: критичні секції шва app_os.h, вікно зйомки AO Camera
  *          (App_CaptureBegin / LineDone / End, qp-design.md §6.1), хуки і лічильник
  *          run-time stats.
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

#include "ao.h"
#include "FreeRTOS.h"
#include "task.h"

#include <stdint.h>
#include <stdio.h>

/* ---- Об'єкти ядра: усе статичне (rtos-design.md §1, п. 5) ---------------------- */

#define STACK_ALIGNED   __attribute__((aligned(8)))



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

const char *App_LoopName(void)
{
  return "freertos";
}

/* ---- Вікно зйомки кадру (K04, capture_gate.h) -------------------------------------- */

_Static_assert(PRIO_CAMERA_CAPTURE < configMAX_PRIORITIES,
               "PRIO_CAMERA_CAPTURE має бути меншим за configMAX_PRIORITIES");

static UBaseType_t s_cap_base;   /* БАЗОВИЙ пріоритет задачі AO Camera, що знімає */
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

/* Базовий пріоритет задачі, що відкриває вікно (ЛР5 — лише AO Camera; ЛР4 — camera або cmd). Не
 * uxTaskPriorityGet(): під час Begin задача може тримати м'ютекс (UART, I2C), на якому чекає
 * вища, і тоді вона має УСПАДКОВАНИЙ пріоритет — повернення «збереженого» зробило б його
 * базовим назавжди (К04, Питання 1). 0 — інша задача, її не піднімаємо. */
static UBaseType_t cap_base_priority(void)
{
  TaskHandle_t cur = xTaskGetCurrentTaskHandle();

  if (cur == AO_Camera->thread)
  {
    return (UBaseType_t)AO_PRIO_CAMERA;   /* ЛР5 (K05): задача AO Camera, пріоритет FreeRTOS = QP */
  }
  return 0U;
}

/* Піднімає пріоритет задачі, що читає лінії, до PRIO_CAMERA_CAPTURE (рівень fsm). Прапорець
 * «вікно відкрите» зупиняє проходи, які ще не почалися; піднятий пріоритет зупиняє ті, що
 * ВЖЕ почалися і сплять (BMP180, очікування Flash, м'ютекс UART): без нього вони прокинулись би
 * посеред кадру й витіснили б камеру між лініями на довше за ≈ 6,7 мс. Вікно відкриває лише
 * AO Camera (кадр тривоги або команда CAM …), тож статичних змінних досить. */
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

/* ЛР5 (K05): AO Camera між лініями не спить тут — вона ставить LINE_DUE і виходить із кроку. Лишається
 * догін тіків по кожній лінії (qp-design.md §6.1, п. 4) */
void App_CaptureLineDone(void)
{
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

/* ---- Задачі ------------------------------------------------------------------------ */

/* ЛР5 (K03): задачі fsm немає — машину станів замка виконує AO Lock (App/ao/ao_lock.c) */

/* ЛР5 (K04): задач buttons і security, таймера tmrKeyDeb немає — AO Buttons і Security
 * (App/ao/ao_buttons.c, ao_security.c) */

/* ЛР5 (K06): задачі cmd немає. Команди STATS, MEM, TASKS, QSTAT, VER виконує AO Console
 * (console_bridge.c), CAM … — AO Camera, журнальні — AO Storage; нагляд за MPU-6050 і I2C
 * (AppTasks_SensorServicePass) — AO Security. Клавіші стенда ЛР2 у прошивці ЛР5 не виконуються. */

/* ЛР5 (K05): задачі camera немає — кадр тривоги і команди CAM … виконує AO Camera (App/ao/ao_camera.c) */

void AppRtos_Start(void)
{
  /* ЛР5 (K06): прикладних задач, крім задач AO (bsp.c), немає. Шов app_os.h лишився: App_OsWake()
   * і App_LogLock() — слабкі порожні (app_os_weak.c): журнал веде лише AO Storage, будити нікого */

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
