/**
  ******************************************************************************
  * @file    bsp.c
  * @brief   ЛР5 (K02): BSP для QP/C поверх FreeRTOS (методичка ЛР5 §5.5, §7.5).
  *
  *          - BSP_Run(): QF_init() → задачі ЛР4, що ще не стали AO (AppRtos_Start) →
  *            таблиця підписників → старт AO → QF_run(). Задачі ЛР4 зникають у K06, коли
  *            їх замінять AO (docs/qp-design.md §2), тоді тут лишаються лише AO.
  *          - QF_onStartup(): пріоритети NVIC уже виставлено як у ЛР4 (EXTI і DMA / USART2 —
  *            Core/Src/gpio.c, Platform/platform_io.c; межа configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY
  *            = 5), тож тут нічого не змінюється — методичка §7.5, п. 3: «як у ЛР4».
  *          - Q_onError(): рядок FATAL у форматі ЛР4 і перезапуск МК (методичка §7.5, п. 5).
  *          - BSP_TickHook(): часові події QP з хука тіку FreeRTOS (§5.6).
  *          Пули подій реєструє той, хто додає перший динамічний тип події (K03–K05, H02–H05):
  *          QF_poolInit() у порядку зростання блоку, docs/qp-design.md §5.3.
  ******************************************************************************
  */
#include "bsp.h"
#include "app_rtos.h"
#include "app_rtos_cfg.h"
#include "main.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ao.h"
#include "qp_probe.h"
#include "ao_i2cbus.h"
#include "bus_bridge.h"
#include "log_sink.h"
#include "platform.h"

#include <stdint.h>

Q_DEFINE_THIS_MODULE("bsp")

/* Інтервали AO рахуються в тіках FreeRTOS (MS() в ao.h) */
_Static_assert(AO_TICKS_PER_SEC == (uint32_t)configTICK_RATE_HZ, "MS() має йти за тіком FreeRTOS");
/* Методичка §5.5: пріоритет задачі AO = пріоритет QP, тож configMAX_PRIORITIES ≥ QF_MAX_ACTIVE;
 * рівень вікна зйомки — теж задача FreeRTOS */
_Static_assert(configMAX_PRIORITIES >= QF_MAX_ACTIVE, "configMAX_PRIORITIES < QF_MAX_ACTIVE");
_Static_assert(AO_TASK_PRIO_CAPTURE < configMAX_PRIORITIES, "рівень вікна зйомки поза configMAX_PRIORITIES");
_Static_assert(AO_PRIO_BUTTONS < AO_TASK_PRIO_CAPTURE, "рівень вікна зйомки має бути вищим за всі AO");
_Static_assert((PRIO_CAMERA_CAPTURE >= AO_TASK_PRIO_CAPTURE) || (PRIO_CAMERA_CAPTURE == PRIO_CAMERA),
               "вікно зйомки задачі camera ЛР4 має бути вище за всі AO (або підняття вимкнено)");
_Static_assert(configSUPPORT_STATIC_ALLOCATION == 1, "порт QP/C створює задачі й черги AO статично");
_Static_assert(configUSE_TICK_HOOK == 1, "часові події QP обслуговує vApplicationTickHook");

/* ---- Пам'ять AO: усе статично (методичка §5.10) --------------------------------- */
static QSubscrList l_subscrSto[MAX_PUB_SIG];

#define TBD_QP_PROBE_QUEUE_LEN    4U     /* лише PROBE_TICK, одна в черзі */
#define TBD_QP_PROBE_STACK_WORDS  160U   /* як найменший стек задачі ЛР4 (buttons, fsm); уточнює STACK */

static QEvtPtr     l_probeQSto[TBD_QP_PROBE_QUEUE_LEN];
static StackType_t l_probeStk[TBD_QP_PROBE_STACK_WORDS];

/* Пули подій (docs/qp-design.md §5.3), за зростанням блоку. Кількість — стартова, за вимірами */
#define TBD_POOL_SMALL_BLOCKS  16U
#define TBD_POOL_LOG_BLOCKS    8U

typedef union { QEvt e; BusReqEvt req; BusDoneEvt done; } small_evt_t;

static QF_MPOOL_EL(small_evt_t) l_smallPool[TBD_POOL_SMALL_BLOCKS];
static QF_MPOOL_EL(LogLineEvt)  l_logPool[TBD_POOL_LOG_BLOCKS];

/* I2cBus (H02) */
#define TBD_I2CBUS_QUEUE_LEN    8U     /* клієнти (місток задач ЛР4, далі AO) + BUS_RECOVER */
#define TBD_I2CBUS_STACK_WORDS  256U   /* vsnprintf рядка fault; уточнює STACK */

static QEvtPtr     l_busQSto[TBD_I2CBUS_QUEUE_LEN];
static StackType_t l_busStk[TBD_I2CBUS_STACK_WORDS];

static const i2cbus_port_t l_busPort = { Platform_BusWrite, Platform_BusReadReg, Platform_BusSccbRead,
                                         Platform_BusProbe, Platform_BusRecover };

/* LogSink на місці Console (до H04). Черга більша за AO_LOG_QUEUE_MARGIN */
#define TBD_LOGSINK_QUEUE_LEN    12U
#define TBD_LOGSINK_STACK_WORDS  320U   /* як logger ЛР4: printf */

static QEvtPtr     l_sinkQSto[TBD_LOGSINK_QUEUE_LEN];
static StackType_t l_sinkStk[TBD_LOGSINK_STACK_WORDS];

void BSP_Run(void)
{
    QF_init();   /* перший виклик QP: після HAL і App_Init (методичка §6.1) */

    /* Задачі й таймери ЛР4, які ще не стали AO; планувальник не стартує (K02) */
    AppRtos_Start();

    QActive_psInit(l_subscrSto, Q_DIM(l_subscrSto));

    QF_poolInit(l_smallPool, sizeof(l_smallPool), sizeof(l_smallPool[0]));
    QF_poolInit(l_logPool, sizeof(l_logPool), sizeof(l_logPool[0]));

    /* Власники — раніше за клієнтів */
    LogSink_ctor();
    QActive_setAttr(AO_Console, TASK_NAME_ATTR, "LogSink");
    QActive_start(AO_Console, (QPrioSpec)AO_PRIO_CONSOLE, l_sinkQSto, Q_DIM(l_sinkQSto),
                  l_sinkStk, sizeof(l_sinkStk), (void *)0);

    I2cBus_ctor(&l_busPort);
    QActive_setAttr(AO_I2cBus, TASK_NAME_ATTR, "I2cBus");
    QActive_start(AO_I2cBus, (QPrioSpec)AO_PRIO_I2CBUS, l_busQSto, Q_DIM(l_busQSto),
                  l_busStk, sizeof(l_busStk), (void *)0);
    BusBridge_Init();

    QpProbe_ctor();
    QActive_setAttr(AO_QpProbe, TASK_NAME_ATTR, "QpProbe");
    QActive_start(AO_QpProbe, (QPrioSpec)AO_PRIO_PROBE,
                  l_probeQSto, Q_DIM(l_probeQSto),
                  l_probeStk, sizeof(l_probeStk), (void *)0);

    (void)QF_run();   /* QF_onStartup() і vTaskStartScheduler(); не повертається */

    /* Сюди — лише якщо ядру не вистачило пам'яті на IDLE */
    Q_ERROR_ID(100);
}

/* ---- Колбеки QF ------------------------------------------------------------------ */

void QF_onStartup(void)
{
    /* Пріоритети NVIC і переривання — як у ЛР4 (див. шапку файла) */
}

void QF_onCleanup(void)
{
}

Q_NORETURN Q_onError(char const * const module, int_t const id)
{
    __disable_irq();
    AppRtos_FatalPuts("\r\nFATAL q_error module=");
    AppRtos_FatalPuts((module != (char const *)0) ? module : "?");
    AppRtos_FatalPuts(" id=");
    AppRtos_FatalPutu((unsigned)id);
    AppRtos_FatalPuts("\r\n");
    AppRtos_FatalFlush();
    NVIC_SystemReset();
    for (;;)
    {
    }
}

/* ---- Хук тіку: часові події -------------------------------------------------- */

void BSP_TickHook(void)
{
    BaseType_t woken = pdFALSE;

    QTIMEEVT_TICK_FROM_ISR(0U, &woken, (void *)0);
    portYIELD_FROM_ISR(woken);
}
