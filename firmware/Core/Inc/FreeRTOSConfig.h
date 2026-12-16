/**
  ******************************************************************************
  * @file    FreeRTOSConfig.h
  * @brief   ЛР4 (K02): конфігурація ядра FreeRTOS для SmartLock (STM32F411, 96 МГц).
  *
  *          Кожен параметр, що відрізняється від типового, пояснено в
  *          docs/rtos-design.md §9. Версія ядра — firmware/Middlewares/FreeRTOS
  *          (submodule FreeRTOS-Kernel V11.3.3), порт GCC/ARM_CM4F, heap_4.
  ******************************************************************************
  */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#ifndef __ASSEMBLER__
#include <stdint.h>
extern uint32_t SystemCoreClock;
/* app_rtos.c: 64-бітний лічильник run-time stats на DWT (rtos-design.md §8, рішення 6) */
void     AppRtos_RunTimeInit(void);
uint64_t AppRtos_RunTimeCounter(void);
/* app_rtos.c: «FATAL assert …» в UART і зупинка */
void     AppRtos_AssertFailed(const char *file, int line);
#endif

/* ---- Планувальник --------------------------------------------------------- */
#define configUSE_PREEMPTION                     1
#define configUSE_TIME_SLICING                   1   /* рівні пріоритети в задачах сценаріїв ОС; AO — усі різні */
#define configUSE_PORT_OPTIMISED_TASK_SELECTION  1   /* CLZ Cortex-M4; до 32 пріоритетів */
#define configCPU_CLOCK_HZ                       ( SystemCoreClock )
/* Тік, heap і контроль стеку можна перевизначити з make (-D…) для збірок сценаріїв
 * ОС (H05): тік 100 Гц, малий heap, без контролю стеку. Типові значення — для S1–S3. */
#ifndef configTICK_RATE_HZ
#define configTICK_RATE_HZ                       1000   /* 1 мс, як HAL_GetTick у ЛР3 */
#endif
/* ЛР5 (K02, методичка §7.5): не менше за QF_MAX_ACTIVE = 10 — у порті пріоритет задачі AO
 * дорівнює пріоритету QP; рівень 10 — лише вікно зйомки камери (qp-design.md §2, §6.1). ЛР4: 8 */
#define configMAX_PRIORITIES                     11
#define configMINIMAL_STACK_SIZE                 128    /* слів; стек IDLE */
#define configMAX_TASK_NAME_LEN                  12
#define configTICK_TYPE_WIDTH_IN_BITS            TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                  1
#define configSTACK_DEPTH_TYPE                   uint32_t
#define configMESSAGE_BUFFER_LENGTH_TYPE         size_t
#define configENABLE_BACKWARD_COMPATIBILITY      0
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS  0
#define configUSE_MINI_LIST_ITEM                 1

/* ---- Синхронізація --------------------------------------------------------- */
#define configUSE_TASK_NOTIFICATIONS             1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES    1   /* ЛР5 (K06): індексу camera (ЛР4) немає — кадр знімає AO Camera */
#define configUSE_MUTEXES                        1   /* mI2c, mSpi, mUartTx (§3.2) */
#define configUSE_RECURSIVE_MUTEXES              0
#define configUSE_COUNTING_SEMAPHORES            1
#define configUSE_QUEUE_SETS                     0
#define configQUEUE_REGISTRY_SIZE                8   /* імена черг і м'ютексів для налагодження */

/* ---- Програмні таймери (§3.3) --------------------------------------------- */
/* ЛР5 (K06): у прошивці таймерів FreeRTOS немає — дедлайни ведуть часові події QP (QTimeEvt),
 * тож задачі Tmr Svc теж немає. Лише сценарії ОС (H05, OS_SCENARIO) створюють tmrBusy. */
#if defined(OS_SCENARIO)
#define configUSE_TIMERS                         1
#else
#define configUSE_TIMERS                         0
#endif
#define configTIMER_TASK_PRIORITY                7   /* Tmr Svc (лише OS_SCENARIO); AO 8–9 і вікно зйомки 10 — вище */
#define configTIMER_QUEUE_LENGTH                 10
#define configTIMER_TASK_STACK_DEPTH             256 /* слів */

/* ---- Пам'ять ---------------------------------------------------------------
 * Усі об'єкти застосунку статичні (§1, п. 5). heap_4 — лише резерв для ядра й
 * випадкових динамічних об'єктів; заповнення видно в рядку OSHEAP (M01, M02). */
#define configSUPPORT_STATIC_ALLOCATION          1
#define configSUPPORT_DYNAMIC_ALLOCATION         1
#define configKERNEL_PROVIDED_STATIC_MEMORY      1   /* стеки IDLE і Tmr Svc дає ядро */
#ifndef configTOTAL_HEAP_SIZE
#define configTOTAL_HEAP_SIZE                    ( 4U * 1024U )
#endif
#define configAPPLICATION_ALLOCATED_HEAP         0

/* newlib: printf викликається лише під м'ютексом mUartTx (§3.2), тож виклики
 * послідовні й окрема struct _reent на задачу не потрібна (економія RAM на кожну
 * задачу). Перевірити в K03, коли друкуватимуть кілька задач. */
#define configUSE_NEWLIB_REENTRANT               0

/* ---- Хуки й перевірки ------------------------------------------------------ */
#define configUSE_IDLE_HOOK                      0
#define configUSE_TICK_HOOK                      1   /* старші 32 біти DWT (§8, рішення 6) */
#ifndef configCHECK_FOR_STACK_OVERFLOW
#define configCHECK_FOR_STACK_OVERFLOW           2   /* межа + контрольний шаблон */
#endif
#define configUSE_MALLOC_FAILED_HOOK             1
#define configUSE_DAEMON_TASK_STARTUP_HOOK       0
#define configASSERT( x )    do { if( ( x ) == 0 ) { AppRtos_AssertFailed( __FILE__, __LINE__ ); } } while( 0 )

/* ---- Статистика (методичка §6.2) -------------------------------------------
 * Лічильник — DWT->CYCCNT (96 МГц), розширений до 64 біт: 32 біти переповнюються
 * кожні 44,7 с, а S2 триває 67 хв (§8, рішення 6). */
#define configGENERATE_RUN_TIME_STATS            1
#define configRUN_TIME_COUNTER_TYPE              uint64_t
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() AppRtos_RunTimeInit()
#define portGET_RUN_TIME_COUNTER_VALUE()         AppRtos_RunTimeCounter()
#define configUSE_TRACE_FACILITY                 1
#define configUSE_STATS_FORMATTING_FUNCTIONS     1
#define configRECORD_STACK_HIGH_ADDRESS          1   /* M01: розмір стека задачі в рядку STACK task= */

/* ЛР5 (I03, методичка ЛР5 §8.2): хронологія AO на аналізаторі — пріоритет задачі, що отримала CPU,
 * двійковим кодом на 4 службових пінах (bsp.c, BSP_TracePrio). 4 біти, бо рівнів 0…10 (IDLE, AO 1…9,
 * вікно зйомки 10). Лише в окремих прогонах для діаграми послідовності: make build
 * EXTRA_DEFS="-DSL_QP_PRIO_TRACE=1". Несумісно з SL_RTOS_TRACE (той самий макрос) і SL_OS_COST (PB0). */
#ifndef SL_QP_PRIO_TRACE
#define SL_QP_PRIO_TRACE                         0
#endif
#if SL_QP_PRIO_TRACE
void BSP_TracePrio(unsigned long prio);
#define traceTASK_SWITCHED_IN()                  BSP_TracePrio( ( unsigned long ) pxCurrentTCB->uxPriority )
#endif

/* Паритет вимірювань з ЛР3 (§8, рішення 8): trace-макроси й автоматичний друк
 * TASKS лише в окремих прогонах. У S1–S3 — 0. Самі макроси додає M01. */
#ifndef SL_RTOS_TRACE
#define SL_RTOS_TRACE                            0
#endif
/* M02: імпульс тіку на PB0 і команда OSCOST CTX (Core/Src/os_cost.c). У S1–S3 — 0 */
#ifndef SL_OS_COST
#define SL_OS_COST                               0
#endif
#if SL_RTOS_TRACE
void OsCost_TraceSwitchedIn(void);
#define traceTASK_SWITCHED_IN()                  OsCost_TraceSwitchedIn()
#endif
#if SL_OS_COST
void OsCost_TickBegin(void);
#define traceTASK_INCREMENT_TICK( xTickCount )   OsCost_TickBegin()
#endif
/* ЛР5 (I02, методичка ЛР5 §8.4): найбільша заповненість черги кожного AO для QSTAT.
 * Розгортається в queue.c, коли задача забирає елемент: uxMessagesWaiting ще включає його.
 * Увімкнено й у S1–S3: лише порівняння вказівника з ≤ QF_MAX_ACTIVE чергами (Core/Src/qp_metrics.c) */
#ifndef SL_QP_QUEUE_TRACE
#define SL_QP_QUEUE_TRACE                        1
#endif
#if SL_QP_QUEUE_TRACE
void QpMetrics_QueueRx(void const *q, unsigned long waiting);
#define traceQUEUE_RECEIVE( pxQueue ) \
    QpMetrics_QueueRx( ( void const * ) ( pxQueue ), ( unsigned long ) ( pxQueue )->uxMessagesWaiting )
#endif

/* ---- Співпрограми — не використовуються ----------------------------------- */
#define configUSE_CO_ROUTINES                    0

/* ---- Переривання (§4) -------------------------------------------------------
 * STM32F4: 4 біти пріоритету, NVIC_PRIORITYGROUP_4 (ставить HAL_Init).
 * Усі ISR, що викликають API ядра (…FromISR), мають пріоритет числом ≥ 5.
 * TIM11 (timebase HAL) — 4: API ядра не викликає, тож критичні секції ядра (BASEPRI) його не
 * маскують. Повне маскування PRIMASK (DHT11, читання ліній кадру) маскує і його — §4.1. */
#define configPRIO_BITS                                4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY        15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY   5
#define configKERNEL_INTERRUPT_PRIORITY      ( configLIBRARY_LOWEST_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )
#define configMAX_SYSCALL_INTERRUPT_PRIORITY ( configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )

/* Обробники ядра стоять у таблиці векторів напряму (порт перевіряє це при старті).
 * Тому в stm32f4xx_it.c їх немає, а в firmware.ioc вимкнено їх генерацію. */
#define configCHECK_HANDLER_INSTALLATION         1
#define vPortSVCHandler                          SVC_Handler
#define xPortPendSVHandler                       PendSV_Handler
#define xPortSysTickHandler                      SysTick_Handler

/* ---- Доступні функції API -------------------------------------------------- */
#define INCLUDE_vTaskPrioritySet                 1
#define INCLUDE_uxTaskPriorityGet                1
#define INCLUDE_vTaskDelete                      0
#define INCLUDE_vTaskSuspend                     1
#define INCLUDE_xTaskDelayUntil                  1
#define INCLUDE_vTaskDelay                       1
#define INCLUDE_xTaskGetSchedulerState           1
#define INCLUDE_xTaskGetCurrentTaskHandle        1
#define INCLUDE_uxTaskGetStackHighWaterMark      1
#define INCLUDE_xTaskGetIdleTaskHandle           1
#define INCLUDE_eTaskGetState                    1
#define INCLUDE_xTimerPendFunctionCall           configUSE_TIMERS   /* ЛР5 (K06): лише зі сценаріями ОС */
#define INCLUDE_xTaskAbortDelay                  0
#define INCLUDE_xTaskGetHandle                   1
#define INCLUDE_xSemaphoreGetMutexHolder         1

#endif /* FREERTOS_CONFIG_H */
