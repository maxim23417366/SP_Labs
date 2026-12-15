/**
  ******************************************************************************
  * @file    app_os.h
  * @brief   ЛР4 (K03): шов між App/ і ОС — критичні секції та пробудження задач.
  *
  *          App/ не знає про FreeRTOS і лишається придатним для хостових тестів
  *          (make test). Усе, що потрібно від ОС, — виклики з цього файлу.
  *          Слабкі реалізації за замовчуванням (app_os_weak.c) нічого не роблять:
  *          так працює Super Loop ЛР3 і тести. Сильні реалізації — у прошивці
  *          (Core/Src/app_rtos.c): taskENTER_CRITICAL, сповіщення задач.
  *
  *          Критична секція — кілька інструкцій над спільним станом (кільце,
  *          FIFO, лічильник). У ній немає printf, шини й очікувань. Секції
  *          вкладаються.
  ******************************************************************************
  */
#ifndef APP_OS_H
#define APP_OS_H

#include <stdbool.h>

/* Задачі, яких будять після того, як для них покладено роботу */
typedef enum
{
    APP_TASK_FSM = 0,   /* подія в черзі FSM (event_queue.c) */
    APP_TASK_STORAGE,   /* запис у FIFO журналу (sl_journal.c) */
    APP_TASK_LOGGER,    /* запис у кільці EVT (evt.c) */
    APP_TASK_CAMERA,    /* запит кадру з ID тривоги (camera.c), кінець команди CAM / експорту */
    APP_TASK_ENV,       /* K04 (С3): вікно зйомки закрилось — наздогнати відкладений прохід env */
    APP_TASK_COUNT
} app_os_task_t;

/* Захист стану, який пишуть кілька задач. Вхід і вихід парні; з ISR не викликати. */
void App_CriticalEnter(void);
void App_CriticalExit(void);

/* Довга взаємна блокування журналу у Flash (storage.c): задачі storage і cmd пишуть у той самий
 * s_log кількома SPI-транзакціями з очікуванням, тож критичної секції замало. НЕ рекурсивна: той,
 * хто тримає, її повторно не бере. З ISR не викликати. До старту планувальника і в тестах — нічого
 * не робить. Порядок захоплення з іншими блокуваннями: LogLock → mSpi → mUartTx. */
void App_LogLock(void);
void App_LogUnlock(void);

#include <stdint.h>

/* ЛР5 (H03): після старту ядра журналом володіє AO Storage. true — виклик виконав він, false —
 * власника ще немає (до старту ядра, тести): працюють FIFO sl_journal.c і storage.c, як у ЛР4.
 * Сильні версії — Core/Src/storage_bridge.c; з критичної секції не викликати. */
typedef enum
{
    APP_JOURNAL_DUMP = 0,    /* d */
    APP_JOURNAL_BENCH,       /* e */
    APP_JOURNAL_CORRUPT,     /* z */
    APP_JOURNAL_ERASE        /* LOG ERASE */
} app_journal_cmd_t;

typedef struct
{
    uint32_t pending;
    uint32_t max_depth;
    uint32_t stored;
    uint32_t unsaved;
    uint32_t dropped;
    uint32_t last_id;
} app_journal_stats_t;

bool App_JournalOwnerLog(uint8_t type, uint32_t arg, uint32_t ref, uint32_t *id);
bool App_JournalOwnerCmd(app_journal_cmd_t cmd);
bool App_JournalOwnerStats(app_journal_stats_t *out);

/* Розбудити задачу після того, як їй покладено роботу. Не блокує, безпечно
 * викликати і до створення задач (тоді нічого не робить). */
void App_OsWake(app_os_task_t t);

#include <stdint.h>   /* uint32_t для App_OsWakeArg; <stdbool.h> угорі — як у M01 */

/* K04: те саме, але з числом для задачі. Для APP_TASK_CAMERA — ID тривоги: сильна реалізація
 * кладе його у власний індекс сповіщень (eSetValueWithoutOverwrite), окремий від лічильних
 * сповіщень решти задач. Число лише супроводжує пробудження: єдине джерело правди про запит —
 * слот у camera.c (App_CriticalEnter), тож зайняте сповіщення нічого не губить. Для решти задач
 * збігається з App_OsWake(). */
void App_OsWakeArg(app_os_task_t t, uint32_t arg);

/* K04: вікно зйомки кадру — час, коли процесор читає лінії з датчика (camera_dvp.c) і будь-яка
 * затримка між лініями псує кадр. capture_gate.c викликає ці дві функції на межах вікна (лише
 * парно і не вкладено). Слабкі версії порожні (Super Loop і тести). Сильні (app_rtos.c):
 * Begin — запам'ятати DWT / тік ОС / тік HAL і підняти пріоритет задачі, що знімає; End —
 * догнати тіки, втрачені під час маскування переривань (xTaskCatchUpTicks + HAL), повернути
 * пріоритет. Прапорець «вікно відкрите» веде App (App_CaptureActive, capture_gate.h). */
void App_CaptureBegin(void);
void App_CaptureEnd(void);

/* K04 (С4, С5): початок проміжку між двома лініями кадру (≈ 6,7 мс), переривання розмасковано.
 * Викликається з вікна, після кожної прочитаної лінії. Сильна (app_rtos.c): 1) догнати тіки HAL
 * і ОС, втрачені під маскою цієї лінії, — так відставання годинників у вікні не росте до ≈ 85 мс,
 * а лишається ≲ 2 мс; 2) taskYIELD(): fsm (пріоритет 4, рівний піднятому camera) виконується
 * тут, у проміжку, а не відбирає CPU за round-robin посеред HREF наступної лінії. Слабка — порожня. */
void App_CaptureLineGap(uint32_t next_line_us);

/* ЛР5 (K05): AO Camera після кожної лінії — лише догнати тіки ОС і HAL, втрачені під маскою.
 * Чекає до наступної лінії вона сама (часова подія LINE_DUE), а не тут. */
void App_CaptureLineDone(void);

/* Ім'я циклу в банері «BUILD,…,loop=<ім'я>»: «superloop», коли керує App_Loop(),
 * і «freertos» у прошивці ЛР4. Банер друкується в App_Init() ще до старту ядра,
 * тому ім'я дає функція, а не прапорець, який виставляє AppRtos_Start(). */
const char *App_LoopName(void);

/* ЛР4 (M01): метрики ОС у UART (metrics-spec.md §3.7). Викликаються лише з команд у cmd.c.
 * App_OsPrintMem — рядки STACK task=… для кожної задачі і OSHEAP (після рядків MEM ЛР3).
 * App_OsTasksCommand — «TASKS» і «TASKS RESET»; true, якщо рядок — одна з цих команд.
 * Без ОС (ЛР3, тести) нічого не друкують, а TASKS — невідома команда. */
void App_OsPrintMem(void);
bool App_OsTasksCommand(const char *line);
/* ЛР5 (I02): «QSTAT» і «QSTAT RESET» — черги AO, пули, втрати (Core/Src/qp_metrics.c) */
bool App_OsQstatCommand(const char *line);

/* ЛР4 (M02): «OSCOST CTX» і «TRACE» (Core/Src/os_cost.c, вимірювальна збірка); true — команду оброблено */
bool App_OsCostCommand(const char *line);

#endif /* APP_OS_H */
