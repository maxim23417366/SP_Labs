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
  *          I02 (QSTAT): після кожного QActive_start() — BSP_traceAo(), після кожного
  *          QF_poolInit() — BSP_tracePool() (Core/Src/qp_metrics.c).
  ******************************************************************************
  */
#include "bsp.h"
#include "app_rtos.h"
#include "app_rtos_cfg.h"
#include "main.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ao.h"
#include "ao_console.h"
#include "ao_env.h"
#include "ao_flash.h"
#include "ao_i2cbus.h"
#include "ao_buttons.h"
#include "ao_camera.h"
#include "ao_lock.h"
#include "ao_log.h"
#include "ao_security.h"
#include "ao_storage.h"
#include "app.h"
#include "bus_bridge.h"
#include "console_bridge.h"
#include "platform.h"
#include "qp_metrics.h"
#include "smartlock_hooks.h"
#include "storage.h"
#include "storage_bridge.h"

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

/* ---- I03: хронологія AO — пріоритет поточної задачі на 4 пінах (методичка §8.2) ---------- */
#if SL_QP_PRIO_TRACE && (SL_RTOS_TRACE || SL_OS_COST || defined(OS_SCENARIO))
#error "SL_QP_PRIO_TRACE: traceTASK_SWITCHED_IN зайнятий (SL_RTOS_TRACE) або PB0 — імпульс тіку (SL_OS_COST, OS_SCENARIO)"
#endif
#if SL_QP_PRIO_TRACE
/* Біт 0 — PB0 (A3), біт 1 — PB7 (CN7-21), біт 2 — PB3 (CN10-31, SWO не використовується),
 * біт 3 — PA15 (CN7-17, JTDI; SWD лишається на PA13 / PA14). PB1 REACT, PB2 CAMERA, PB12 STORAGE
 * не чіпаємо — на тому самому записі видно й реакцію, і зйомку. Піни — пропозиція I03, погодити з
 * Собковичем (канали аналізатора — docs/metrics/metrics-spec.md §3.9). */
#define TRACE_PRIO_B_PINS  (GPIO_PIN_0 | GPIO_PIN_7 | GPIO_PIN_3)
#define TRACE_PRIO_A_PIN   GPIO_PIN_15

static void trace_prio_init(void)
{
    GPIO_InitTypeDef g = { 0 };

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Pin   = TRACE_PRIO_B_PINS;
    HAL_GPIO_Init(GPIOB, &g);
    g.Pin   = TRACE_PRIO_A_PIN;
    HAL_GPIO_Init(GPIOA, &g);
    BSP_TracePrio(0UL);
}

/* З traceTASK_SWITCHED_IN (tasks.c, контекст перемикання): два записи BSRR, без HAL.
 * uxPriority — поточний пріоритет: у вікні зйомки Camera показує 10, успадкування м'ютекса —
 * піднятий рівень. 0 — IDLE. */
void BSP_TracePrio(unsigned long prio)
{
    uint32_t set_b = (((prio & 1UL) != 0UL) ? (uint32_t)GPIO_PIN_0 : 0U)
                   | (((prio & 2UL) != 0UL) ? (uint32_t)GPIO_PIN_7 : 0U)
                   | (((prio & 4UL) != 0UL) ? (uint32_t)GPIO_PIN_3 : 0U);

    GPIOB->BSRR = ((uint32_t)TRACE_PRIO_B_PINS << 16) | set_b;   /* set має перевагу над reset */
    GPIOA->BSRR = ((prio & 8UL) != 0UL) ? (uint32_t)TRACE_PRIO_A_PIN : ((uint32_t)TRACE_PRIO_A_PIN << 16);
}
#else
static void trace_prio_init(void)
{
}
#endif

/* ---- Пам'ять AO: усе статично (методичка §5.10) --------------------------------- */
static QSubscrList l_subscrSto[MAX_PUB_SIG];

/* Camera (K05): CAPTURE_REQ / CANCEL від Lock, CAM_CMD, відповіді I2cBus і Flash, власні CHUNK і
 * часові — кожного по одній; стек — як задача camera ЛР4 (vsnprintf рядка CAM,…, кадр по лініях) */
#define TBD_CAMERA_QUEUE_LEN    12U
#define TBD_CAMERA_STACK_WORDS  TBD_STACK_CAMERA_WORDS

static QEvtPtr     l_cameraQSto[TBD_CAMERA_QUEUE_LEN];
static StackType_t l_cameraStk[TBD_CAMERA_STACK_WORDS];

/* Пули подій (docs/qp-design.md §5.3), за зростанням блоку. Кількість — стартова, за вимірами */
#ifndef TBD_POOL_SMALL_BLOCKS
#define TBD_POOL_SMALL_BLOCKS  48U   /* 16 відкладених LOG + запити й відповіді; K03: + черга Lock 12 і LOG_ID тривог */
#endif
#ifndef TBD_POOL_LINE_BLOCKS
#define TBD_POOL_LINE_BLOCKS   8U    /* LINE: решта команд чекає в DMA-кільці */
#endif
#define TBD_POOL_LOG_BLOCKS    12U

typedef union { QEvt e; BusReqEvt req; BusDoneEvt done; FlashReqEvt flash; LogEvt log; LockEvt lock;
                CaptureReqEvt capreq; CaptureDoneEvt cap; } small_evt_t;

static QF_MPOOL_EL(small_evt_t) l_smallPool[TBD_POOL_SMALL_BLOCKS];
static QF_MPOOL_EL(LineEvt)     l_linePool[TBD_POOL_LINE_BLOCKS];
static QF_MPOOL_EL(LogLineEvt)  l_logPool[TBD_POOL_LOG_BLOCKS];

/* I2cBus (H02) */
#define TBD_I2CBUS_QUEUE_LEN    8U     /* клієнти (місток задач ЛР4, далі AO) + BUS_RECOVER */
#define TBD_I2CBUS_STACK_WORDS  256U   /* vsnprintf рядка fault; уточнює STACK */

static QEvtPtr     l_busQSto[TBD_I2CBUS_QUEUE_LEN];
static StackType_t l_busStk[TBD_I2CBUS_STACK_WORDS];

static const i2cbus_port_t l_busPort = { Platform_BusWrite, Platform_BusReadReg, Platform_BusSccbRead,
                                         Platform_BusProbe, Platform_BusRecover };

/* Flash і Storage (H03) */
#define TBD_FLASH_QUEUE_LEN      8U
#define TBD_FLASH_STACK_WORDS    256U
#define TBD_STORAGE_QUEUE_LEN    16U
#define TBD_STORAGE_STACK_WORDS  352U   /* як задача storage ЛР4 */
_Static_assert(TBD_STORAGE_QUEUE_LEN > STORAGE_QUEUE_RESERVE, "черга Storage — лише службові місця");
/* H06, сценарій 35 A: пул запитів до шин навмисно з 1 блоку (docs/lab_5/qp-scenarios.md) */
#ifndef QP_SCN_POOL_TINY
#define QP_SCN_POOL_TINY  0
#endif
_Static_assert((TBD_POOL_SMALL_BLOCKS >= (STORAGE_DEFER_LEN + STORAGE_POOL_MARGIN)) || (QP_SCN_POOL_TINY != 0),
               "пул не вміщає чергу відкладених LOG");

static QEvtPtr     l_flashQSto[TBD_FLASH_QUEUE_LEN];
static StackType_t l_flashStk[TBD_FLASH_STACK_WORDS];
static QEvtPtr     l_storageQSto[TBD_STORAGE_QUEUE_LEN];

/* Lock (K03): події задач ЛР4 як qFsm ЛР4 (TBD_EVQ_LEN 8) + LOG_ID, CAPTURE_DONE, дві часові */
#define TBD_LOCK_QUEUE_LEN    12U
#define TBD_LOCK_STACK_WORDS  256U   /* ЛР4 fsm — 160; тут ще Storage_post і запит кадру; уточнює STACK */

static QEvtPtr     l_lockQSto[TBD_LOCK_QUEUE_LEN];
static StackType_t l_lockStk[TBD_LOCK_STACK_WORDS];

/* Buttons і Security (K04). Черги: статичні події з EXTI (по одній на фронт; самі фронти не губляться —
 * вони в кільці key_edges / мітках perf) і службові: Buttons — BTN_TIMEOUT; Security — SEC_TICK,
 * BUS_DONE, SERVO_MOVED. ISR лишає місце службовим (IRQ_POST_MARGIN), інакше шум на PIR заповнив би
 * чергу і часова подія викликала б Q_onError */
#define TBD_BUTTONS_QUEUE_LEN     8U
#define TBD_BUTTONS_STACK_WORDS   TBD_STACK_BUTTONS_WORDS    /* як задача buttons ЛР4; уточнює STACK */
#define TBD_SECURITY_QUEUE_LEN    12U
#define IRQ_POST_MARGIN           4U   /* ≥ службових подій, що можуть стояти одночасно (3) + 1 */
_Static_assert(TBD_BUTTONS_QUEUE_LEN > IRQ_POST_MARGIN, "черга Buttons — лише службові місця");
_Static_assert(TBD_SECURITY_QUEUE_LEN > IRQ_POST_MARGIN, "черга Security — лише службові місця");
#define TBD_SECURITY_STACK_WORDS  TBD_STACK_SECURITY_WORDS   /* app_rtos_cfg.h; уточнює STACK */

static QEvtPtr     l_buttonsQSto[TBD_BUTTONS_QUEUE_LEN];
static StackType_t l_buttonsStk[TBD_BUTTONS_STACK_WORDS];
static QEvtPtr     l_securityQSto[TBD_SECURITY_QUEUE_LEN];
static StackType_t l_securityStk[TBD_SECURITY_STACK_WORDS];

/* EXTI може спрацювати ще в App_Init, до черг AO: до старту AO події не шлються (фронти
 * лишаються в кільці key_edges і мітках perf — перший прохід їх забере) */
static volatile bool l_irqAoReady;
static StackType_t l_storageStk[TBD_STORAGE_STACK_WORDS];
static w25q64_t    l_flashDev;   /* пристрій власника: шина без м'ютекса, без exec */

/* Console (H04). Стек: vsnprintf і буфер фонового рядка 160 Б */
#ifndef TBD_CONSOLE_QUEUE_LEN
#define TBD_CONSOLE_QUEUE_LEN    32U
#endif
#define TBD_CONSOLE_STACK_WORDS  512U   /* qp-design.md §2 */
_Static_assert(TBD_CONSOLE_QUEUE_LEN > AO_LOG_QUEUE_MARGIN, "черга Console — лише службові місця");
_Static_assert(CONSOLE_DEFER_LEN >= TBD_POOL_LOG_BLOCKS, "відкладені LOG_LINE можуть губитись");
_Static_assert(CONSOLE_DEFER_LINES >= TBD_POOL_LINE_BLOCKS, "відкладені LINE можуть губитись");

static QEvtPtr     l_consoleQSto[TBD_CONSOLE_QUEUE_LEN];
static StackType_t l_consoleStk[TBD_CONSOLE_STACK_WORDS];

/* Env (H05) */
#define TBD_ENV_QUEUE_LEN    8U
#define TBD_ENV_STACK_WORDS  TBD_STACK_ENV_WORDS   /* той самий параметр, що в задачі env: сценарій ОС 2 */

static QEvtPtr     l_envQSto[TBD_ENV_QUEUE_LEN];
static StackType_t l_envStk[TBD_ENV_STACK_WORDS];
static const env_port_t l_envPort = { Platform_Dht11Start, Platform_Dht11Read };

__attribute__((weak)) void QpScenario_Start(void)
{
}

void BSP_Run(void)
{
    /* Записи, зроблені в App_Init(), — ще старим шляхом: журнал монтовано, ядро не працює */
    while (SmartLock_StoragePoll(Platform_Millis()))
    {
    }

    QF_init();   /* перший виклик QP: після HAL і App_Init (методичка §6.1) */
    trace_prio_init();   /* I03: лише SL_QP_PRIO_TRACE=1 — до першого перемикання задач */

    /* Задачі й таймери ЛР4, які ще не стали AO; планувальник не стартує (K02) */
    AppRtos_Start();

    QActive_psInit(l_subscrSto, Q_DIM(l_subscrSto));

    /* I02: після кожного QF_poolInit() — BSP_tracePool() з кількістю блоків, у тому самому порядку */
    QF_poolInit(l_smallPool, sizeof(l_smallPool), sizeof(l_smallPool[0]));
    BSP_tracePool(Q_DIM(l_smallPool));
    QF_poolInit(l_linePool, sizeof(l_linePool), sizeof(l_linePool[0]));
    BSP_tracePool(Q_DIM(l_linePool));
    QF_poolInit(l_logPool, sizeof(l_logPool), sizeof(l_logPool[0]));
    BSP_tracePool(Q_DIM(l_logPool));

    /* Власники — раніше за клієнтів */
    ConsoleBridge_Ctor();
    QActive_setAttr(AO_Console, TASK_NAME_ATTR, "Console");
    QActive_start(AO_Console, (QPrioSpec)AO_PRIO_CONSOLE, l_consoleQSto, Q_DIM(l_consoleQSto),
                  l_consoleStk, sizeof(l_consoleStk), (void *)0);
    BSP_traceAo(AO_Console);   /* I02: черга AO у QSTAT — після кожного QActive_start() */

    I2cBus_ctor(&l_busPort);
    QActive_setAttr(AO_I2cBus, TASK_NAME_ATTR, "I2cBus");
    QActive_start(AO_I2cBus, (QPrioSpec)AO_PRIO_I2CBUS, l_busQSto, Q_DIM(l_busQSto),
                  l_busStk, sizeof(l_busStk), (void *)0);
    BSP_traceAo(AO_I2cBus);
    BusBridge_Init();

    l_flashDev = app_devices.flash;
    l_flashDev.bus = Platform_FlashSpiOwner();
    l_flashDev.exec = NULL;
    Flash_ctor(&l_flashDev);
    QActive_setAttr(AO_Flash, TASK_NAME_ATTR, "Flash");
    QActive_start(AO_Flash, (QPrioSpec)AO_PRIO_FLASH, l_flashQSto, Q_DIM(l_flashQSto),
                  l_flashStk, sizeof(l_flashStk), (void *)0);
    BSP_traceAo(AO_Flash);

    Storage_AoCtor(Storage_Journal(), Storage_Ready(), SmartLock_JournalLastSeq() + 1U);
    QActive_setAttr(AO_Storage, TASK_NAME_ATTR, "Storage");
    QActive_start(AO_Storage, (QPrioSpec)AO_PRIO_STORAGE, l_storageQSto, Q_DIM(l_storageQSto),
                  l_storageStk, sizeof(l_storageStk), (void *)0);
    BSP_traceAo(AO_Storage);
    StorageBridge_Init();

    /* Security (клієнт I2cBus) — до Lock: підписка на SERVO_MOVED уже є, коли Lock рушить засувку */
    Security_ctor();
    QActive_setAttr(AO_Security, TASK_NAME_ATTR, "Security");
    QActive_start(AO_Security, (QPrioSpec)AO_PRIO_SECURITY, l_securityQSto, Q_DIM(l_securityQSto),
                  l_securityStk, sizeof(l_securityStk), (void *)0);
    BSP_traceAo(AO_Security);   /* I02: черга AO у QSTAT */

    /* Camera (клієнт I2cBus і Flash): одразу налаштовує OV7670 через I2cBus. До Lock — Lock
     * надсилає їй CAPTURE_REQ */
    Camera_ctor();
    QActive_setAttr(AO_Camera, TASK_NAME_ATTR, "Camera");
    QActive_start(AO_Camera, (QPrioSpec)AO_PRIO_CAMERA, l_cameraQSto, Q_DIM(l_cameraQSto),
                  l_cameraStk, sizeof(l_cameraStk), (void *)0);
    BSP_traceAo(AO_Camera);   /* I02: черга AO у QSTAT */

    /* Клієнт Storage: після неї. Початковий перехід забирає події, які задачі ЛР4 поклали в
     * кільце до старту (event_queue.c), і далі вони йдуть до Lock подіями */
    Lock_ctor();
    QActive_setAttr(AO_Lock, TASK_NAME_ATTR, "Lock");
    QActive_start(AO_Lock, (QPrioSpec)AO_PRIO_LOCK, l_lockQSto, Q_DIM(l_lockQSto),
                  l_lockStk, sizeof(l_lockStk), (void *)0);
    BSP_traceAo(AO_Lock);

    Env_ctor(&l_envPort, (app_devices.baro_status == DEV_OK) ? &app_devices.baro : (bmp180_t const *)0);
    QActive_setAttr(AO_Env, TASK_NAME_ATTR, "Env");
    QActive_start(AO_Env, (QPrioSpec)AO_PRIO_ENV, l_envQSto, Q_DIM(l_envQSto),
                  l_envStk, sizeof(l_envStk), (void *)0);
    BSP_traceAo(AO_Env);

    /* Buttons — клієнт Lock: після нього */
    Buttons_ctor();
    QActive_setAttr(AO_Buttons, TASK_NAME_ATTR, "Buttons");
    QActive_start(AO_Buttons, (QPrioSpec)AO_PRIO_BUTTONS, l_buttonsQSto, Q_DIM(l_buttonsQSto),
                  l_buttonsStk, sizeof(l_buttonsStk), (void *)0);
    BSP_traceAo(AO_Buttons);
    l_irqAoReady = true;

    ConsoleBridge_Init();   /* останнім: відтоді printf задач і UART — через Console */

    /* H06: збірки сценаріїв QP (qp_scenario.c); у звичайній прошивці — порожня */
    QpScenario_Start();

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

/* H06: збірка сценарію дописує до рядка FATAL свої поля (35 A — сигнал події, на якій вичерпався
 * пул). Викликається з вимкненими перериваннями; лише AppRtos_FatalPuts / FatalPutu */
__attribute__((weak)) void QpScenario_FatalExtra(void)
{
}

Q_NORETURN Q_onError(char const * const module, int_t const id)
{
    __disable_irq();
    AppRtos_FatalPuts("\r\nFATAL q_error module=");
    AppRtos_FatalPuts((module != (char const *)0) ? module : "?");
    AppRtos_FatalPuts(" id=");
    AppRtos_FatalPutu((unsigned)id);
    QpScenario_FatalExtra();
    AppRtos_FatalPuts("\r\n");
    AppRtos_FatalFlush();
    NVIC_SystemReset();
    for (;;)
    {
    }
}

/* ---- Вікно зйомки --------------------------------------------------------------- */

void BSP_CaptureWindow(bool open)
{
    static QEvt const open_evt = QEVT_INITIALIZER(CAPTURE_WIN_OPEN_SIG);
    static QEvt const close_evt = QEVT_INITIALIZER(CAPTURE_WIN_CLOSE_SIG);

    QACTIVE_PUBLISH(open ? &open_evt : &close_evt, (void *)0);
}

/* ---- EXTI → AO (Platform_IrqWake, platform.h) ------------------------------------- */

static QEvt const l_btnEdgeEvt = QEVT_INITIALIZER(BTN_EDGE_SIG);
static QEvt const l_pirEdgeEvt = QEVT_INITIALIZER(PIR_EDGE_SIG);
static volatile uint32_t l_irqLost;   /* черга AO повна: подію не надіслано (дані фронту не загублено) */
/* Подія-пробудження вже в черзі AO (індекс SL_IRQ_EDGE_*): ставить ISR, знімає AO на початку обробки
 * (SmartLock_IrqEdgeTaken). Поки стоїть — нові фронти лише в кільці: брязкіт не заповнює чергу */
static volatile uint8_t l_edgeQueued[2];


/* З EXTI (NVIC 5), коли мітку DWT (ev_mark) і кільце фронтів уже оновлено (platform_io.c): лише
 * статична подія, яка будить AO. Черга повна — фронт не губиться: AO забере його з кільця / мітки
 * на наступному проході (своєму або за часовою подією); рахуємо втрачене пробудження */
/* Сценарій 9.3.5 B (H06, збірка QP-35-pool-isr): пробудження Buttons — динамічна подія з малого пулу
 * через Q_NEW_X_FROM_ISR із запасом «усі блоки мінус один», тобто кнопкам доступний один блок і лише
 * тоді, коли пул вільний. Немає місця — Q_NEW_X_FROM_ISR повертає NULL (без Q_onError), рахуємо і будимо
 * статичною подією: фронти й так у кільці key_edges, натискання не губиться. Лічильники — QpScenario. */
#ifndef QP_SCN_ISR_POOL_ONE
#define QP_SCN_ISR_POOL_ONE  0
#endif
volatile uint32_t BSP_ScnIsrNewOk;
volatile uint32_t BSP_ScnIsrNewNull;

static QEvt const *scn_button_evt(QEvt const *fallback)
{
    QEvt *d;

    Q_NEW_X_FROM_ISR(d, QEvt, (uint_fast16_t)(TBD_POOL_SMALL_BLOCKS - 1U), BTN_EDGE_SIG);
    if (d == (QEvt *)0)
    {
        BSP_ScnIsrNewNull++;
        return fallback;
    }
    BSP_ScnIsrNewOk++;
    return d;
}

void Platform_IrqWake(platform_irq_src_t src)
{
    BaseType_t woken = pdFALSE;
    QActive   *ao;
    QEvt const *e;
    unsigned   which;

    if (!l_irqAoReady || ((unsigned)src >= (unsigned)PLATFORM_IRQ_COUNT))
    {
        return;
    }
    if ((src == PLATFORM_IRQ_B1) || (src == PLATFORM_IRQ_KEY))
    {
        ao = AO_Buttons;
        e  = &l_btnEdgeEvt;
        which = SL_IRQ_EDGE_BUTTONS;
    }
    else
    {
        ao = AO_Security;
        e  = &l_pirEdgeEvt;
        which = SL_IRQ_EDGE_SECURITY;
    }
    if (l_edgeQueued[which] != 0U)
    {
        return;   /* попереднє пробудження ще не забрано: AO побачить і цей фронт у кільці */
    }
    if ((QP_SCN_ISR_POOL_ONE != 0) && (which == SL_IRQ_EDGE_BUTTONS))
    {
        e = scn_button_evt(e);   /* лише збірка 35 B: подія з пулу, а без місця — статична */
    }
    if (QACTIVE_POST_X_FROM_ISR(ao, e, IRQ_POST_MARGIN, &woken, (void *)0))
    {
        l_edgeQueued[which] = 1U;   /* до виходу з ISR: AO ще не міг забрати подію */
    }
    else
    {
        l_irqLost++;
    }
    portYIELD_FROM_ISR(woken);
}

uint32_t BSP_IrqWakeLost(void)
{
    return l_irqLost;
}

uint32_t SmartLock_IrqWakeLost(void)   /* DIAG name=buttons irq_lost (sl_diag.c) */
{
    return BSP_IrqWakeLost();
}

void SmartLock_IrqEdgeTaken(uint8_t which)   /* Buttons / Security на початку обробки BTN_EDGE / PIR_EDGE */
{
    if (which < 2U)
    {
        l_edgeQueued[which] = 0U;
    }
}

/* ---- Хук тіку: часові події -------------------------------------------------- */

void BSP_TickHook(void)
{
    BaseType_t woken = pdFALSE;

    QTIMEEVT_TICK_FROM_ISR(0U, &woken, (void *)0);
    portYIELD_FROM_ISR(woken);
}
