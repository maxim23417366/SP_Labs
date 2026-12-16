/**
  ******************************************************************************
  * @file    qp_scenario.c
  * @brief   ЛР5 (H06): збірки сценаріїв QP/C (docs/lab_5/qp-scenarios.md §1).
  *
  *          Кожен сценарій вмикається лише у своїй збірці: make build QP_SCENARIO=N
  *          [QP_VARIANT=A|B] (кореневий Makefile задає -DQP_SCENARIO=N, -DQP_VARIANT_x і
  *          прапорці QP_SCN_… в AO). У звичайній прошивці ЛР5 цей файл порожній, і діє слабка
  *          QpScenario_Start() з bsp.c.
  *
  *          QpScenario_Start() викликає BSP_Run() після старту всіх AO, до QF_run(). Перший
  *          рядок кожної збірки після self-test:
  *              QP_SCENARIO n=<N> var=<A|B|-> log=<ім'я логу> tick_hz=<тік>
  *
  *          Сценарії, яким досить прапорців в AO (тут лише рядок):
  *            22    стек AO Env менший за виміряний (TBD_STACK_ENV_WORDS), рядок QP22
  *            26    тік 1000 / 200 Гц, хук тіку перемикає PB0 (PROBE_LOOP)
  *            32 A  Storage чекає Flash циклом з vTaskDelay(1) в обробнику (QP_SCN_STORAGE_BLOCK)
  *            32 B  I2cBus чекає 5 мс в обробнику запиту (QP_SCN_BUS_WAIT_MS)
  *            34 A  LINE з ISR без запасу (QP_SCN_LINE_ASSERT); черга Console менша за пул LINE
  *            35 A  пул запитів до шин з 1 блоку (QP_SCN_POOL_TINY); FATAL з сигналом події (нижче)
  *          Сценарії з власними AO / задачами (тут):
  *            21    інверсія: AO holder (найнижчий) читає Flash серіями ≈ 850 мс, задача hog займає
  *                  CPU, AO probe (рівень FreeRTOS Storage) міряє очікування FLASH_REQ → FLASH_DONE
  *            23    голодування: AO Busy вище за всі AO не блокується вікнами 100 мс (A) / 1 с (B)
  *            36    CAM_TIMEOUT Lock 200 мс — коротший за зйомку (TBD_CAM_RESULT_TIMEOUT_MS), рядок QP36
  *            31    м'ютекс шини замість I2cBus (A), + hog (B), власник + hog (C)
  *            33    кадр одним кроком (A), 30 мс у Lock (B)
  *            35 B  пробудження кнопок з ISR — з пулу, кнопкам 1 блок
  ******************************************************************************
  */
#include "bsp.h"

#if defined(QP_SCENARIO)

#include <stdio.h>

#include "ao.h"
#include "ao_events.h"
#include "app.h"
#include "app_rtos.h"
#include "app_rtos_cfg.h"
#include "evt.h"
#include "platform.h"

#include "FreeRTOS.h"
#include "task.h"

/* Задачі й AO сценаріїв стартують через 10 с після старту — не заважати self-test (qp-scenarios.md §1) */
#define QP_SCN_START_MS  10000U

/* Пріоритет AO окремо для QP і FreeRTOS (порт ports/freertos: старший байт — рівень FreeRTOS).
 * Тестовим AO потрібні вільні рівні QP, а рівень FreeRTOS — той, що вимагає сценарій */
#define PRIO_SPEC(qp_, rtos_)  ((QPrioSpec)(((uint32_t)(rtos_) << 8U) | (uint32_t)(qp_)))

/* Зайняти CPU на us мікросекунд без блокування (лічильник DWT) */
__attribute__((unused)) static void spin_us(uint32_t us)
{
    uint32_t const start = Platform_Cycles();

    while (Platform_CyclesToUs(Platform_Cycles() - start) < us)
    {
    }
}

#ifndef QP_SCENARIO_NAME
#define QP_SCENARIO_NAME "QP-?"
#endif
#ifndef QP_VARIANT_NAME
#define QP_VARIANT_NAME "-"
#endif

#if (QP_SCENARIO == 21)

/* ======================================================================================
 * 21. Інверсія пріоритетів через AO-власника (§9.2 п. 1; ЛР4 — OS-1, os_scenario.c)
 *
 *   holder  AO, QP 10, FreeRTOS 1 (рівень camera): 10 серій з інтервалом 5 с; серія — фіксована
 *           кількість читань сторінки через FLASH_REQ (≈ TBD_QP21_HOLD_MS роботи без витіснення,
 *           калібрується першими 8 читаннями), PB12 і мітки flash_hold_start / flash_hold_done;
 *   hog     задача FreeRTOS 2 (між holder і probe): кожні 1 000 мс займає CPU на 300 мс, PB0;
 *   probe   AO, QP 11, FreeRTOS 4 (рівень Storage): кожні 100 мс під час серії шле
 *           FLASH_REQ{STATUS}, мітки flash_req / flash_done.
 * Flash (FreeRTOS 5) вища за hog, тож запит probe чекає не більше одного обміну holder, а не
 * всієї серії, як очікування mSpi у ЛР4.
 * ====================================================================================== */

#if (QF_MAX_ACTIVE < 11U)
#error "QP-21: потрібні рівні QP 10 і 11 — збірка задає -DQF_MAX_ACTIVE=11U"
#endif

#define QP21_HOLDER_QP     10U
#define QP21_PROBE_QP      11U
#define QP21_HOLDS         10U
#define QP21_INTERVAL_MS   5000U
#define TBD_QP21_HOLD_MS   850U      /* як OS-1 ЛР4: обсяг SPI-роботи запису кадру */
#define TBD_QP21_PROBE_MS  100U      /* як TBD_JRNL_TEST_MS ЛР4 */
#define TBD_QP21_HOG_PERIOD_MS 1000U
#define TBD_QP21_HOG_BURST_MS  300U
#define QP21_CALIB_READS   8U
#define QP21_PAGE          256U

enum
{
    QP21_START_SIG = MAX_SIG,   /* часова holder: наступна серія */
    QP21_POLL_SIG               /* часова probe: період запиту */
};

typedef struct
{
    QActive  super;
    QTimeEvt next;
    uint32_t reads;      /* читань у серії; 0 — ще не калібровано */
    uint32_t done;       /* читань у поточній серії */
    uint32_t hold;       /* номер серії */
    uint32_t t0;         /* такти DWT початку калібрування */
    uint16_t tag;
} Holder;

typedef struct
{
    QActive  super;
    QTimeEvt poll;
    uint16_t tag;
    bool     waiting;
} Probe;

static Holder  l_holder;
static Probe   l_probe;
static volatile bool l_holding;
static uint8_t l_page[QP21_PAGE];
static uint8_t l_status[4];

static QEvtPtr     l_holderQSto[4];
static QEvtPtr     l_probeQSto[4];
static StackType_t l_holderStk[256];
static StackType_t l_probeStk[256];
static StaticTask_t l_hogTcb;
static StackType_t  l_hogStk[256] __attribute__((aligned(8)));

static void flash_req(QActive *me, uint16_t tag, uint8_t op, uint32_t addr, uint8_t *buf, uint16_t len)
{
    FlashReqEvt *r = Q_NEW(FlashReqEvt, FLASH_REQ_SIG);

    r->replyTo = me;
    r->buf = buf;
    r->addr = addr;
    r->len = len;
    r->tag = tag;
    r->op = op;
    QACTIVE_POST(AO_Flash, &r->super, me);
}

static void holder_read(Holder *me)
{
    me->tag++;
    flash_req(&me->super, me->tag, (uint8_t)FLASH_OP_READ, (me->done % 4096U) * QP21_PAGE, l_page, QP21_PAGE);
}

static QState Holder_waiting(Holder *me, QEvt const *e);
static QState Holder_calibrating(Holder *me, QEvt const *e);
static QState Holder_holding(Holder *me, QEvt const *e);

static QState Holder_initial(Holder *me, void const *par)
{
    (void)par;
    QTimeEvt_armX(&me->next, MS(QP_SCN_START_MS), 0U);
    return Q_TRAN(&Holder_waiting);
}

static QState Holder_waiting(Holder *me, QEvt const *e)
{
    switch (e->sig)
    {
        case QP21_START_SIG:
            if (me->hold >= QP21_HOLDS)
            {
                printf("QP21 done holds=%u\r\n", (unsigned)QP21_HOLDS);
                return Q_HANDLED();
            }
            if (app_devices.flash_status != DEV_OK)
            {
                printf("QP21 skip flash_status=%d\r\n", (int)app_devices.flash_status);
                return Q_HANDLED();
            }
            return (me->reads == 0U) ? Q_TRAN(&Holder_calibrating) : Q_TRAN(&Holder_holding);
        default:
            return Q_SUPER(&QHsm_top);
    }
}

/* Скільки читань дають TBD_QP21_HOLD_MS: робота серії фіксована кількістю читань, тож витіснення
 * holder подовжує серію — у цьому суть сценарію */
static QState Holder_calibrating(Holder *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->done = 0U;
            me->t0 = Platform_Cycles();
            holder_read(me);
            return Q_HANDLED();
        case FLASH_DONE_SIG:
        {
            FlashDoneEvt const *d = Q_EVT_CAST(FlashDoneEvt);

            if ((d->tag != me->tag) || d->busy)
            {
                holder_read(me);   /* мікросхема зайнята (стирання журналу) — повторити */
                return Q_HANDLED();
            }
            if (++me->done < QP21_CALIB_READS)
            {
                holder_read(me);
                return Q_HANDLED();
            }
            {
                uint32_t const us8 = Platform_CyclesToUs(Platform_Cycles() - me->t0);

                me->reads = (us8 == 0U) ? 1000U : ((TBD_QP21_HOLD_MS * 1000U * QP21_CALIB_READS) / us8);
                printf("QP21 calib reads=%lu us_per_read=%lu\r\n", (unsigned long)me->reads,
                       (unsigned long)(us8 / QP21_CALIB_READS));
            }
            return Q_TRAN(&Holder_holding);
        }
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Holder_holding(Holder *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->done = 0U;
            l_holding = true;
            PROBE_ON(PLATFORM_PROBE_STORAGE);
            Evt_LogArg("flash_hold_start", me->hold);
            holder_read(me);
            return Q_HANDLED();
        case Q_EXIT_SIG:
            Evt_LogArg("flash_hold_done", me->hold);
            PROBE_OFF(PLATFORM_PROBE_STORAGE);
            l_holding = false;
            me->hold++;
            QTimeEvt_armX(&me->next, MS(QP21_INTERVAL_MS), 0U);
            return Q_HANDLED();
        case FLASH_DONE_SIG:
        {
            FlashDoneEvt const *d = Q_EVT_CAST(FlashDoneEvt);

            if ((d->tag == me->tag) && !d->busy)
            {
                me->done++;
            }
            if (me->done >= me->reads)
            {
                return Q_TRAN(&Holder_waiting);
            }
            holder_read(me);
            return Q_HANDLED();
        }
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Probe_active(Probe *me, QEvt const *e);

static QState Probe_initial(Probe *me, void const *par)
{
    (void)par;
    QTimeEvt_armX(&me->poll, MS(QP_SCN_START_MS), MS(TBD_QP21_PROBE_MS));
    return Q_TRAN(&Probe_active);
}

static QState Probe_active(Probe *me, QEvt const *e)
{
    switch (e->sig)
    {
        case QP21_POLL_SIG:
            if (l_holding && !me->waiting)
            {
                me->tag++;
                me->waiting = true;
                Evt_Log("flash_req");
                flash_req(&me->super, me->tag, (uint8_t)FLASH_OP_STATUS, 0U, l_status, 1U);
            }
            return Q_HANDLED();
        case FLASH_DONE_SIG:
            if (Q_EVT_CAST(FlashDoneEvt)->tag == me->tag)
            {
                Evt_Log("flash_done");
                me->waiting = false;
            }
            return Q_HANDLED();
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static void hog_task(void *arg)
{
    TickType_t last;

    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(QP_SCN_START_MS));
    last = xTaskGetTickCount();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TBD_QP21_HOG_PERIOD_MS));
        PROBE_ON(PLATFORM_PROBE_LOOP);
        spin_us(TBD_QP21_HOG_BURST_MS * 1000U);
        PROBE_OFF(PLATFORM_PROBE_LOOP);
    }
}

static void scenario_start(void)
{
    TaskHandle_t h;

    QActive_ctor(&l_holder.super, Q_STATE_CAST(&Holder_initial));
    QTimeEvt_ctorX(&l_holder.next, &l_holder.super, QP21_START_SIG, 0U);
    QActive_setAttr(&l_holder.super, TASK_NAME_ATTR, "holder");
    QActive_start(&l_holder.super, PRIO_SPEC(QP21_HOLDER_QP, PRIO_CAMERA), l_holderQSto, Q_DIM(l_holderQSto),
                  l_holderStk, sizeof(l_holderStk), (void *)0);

    QActive_ctor(&l_probe.super, Q_STATE_CAST(&Probe_initial));
    QTimeEvt_ctorX(&l_probe.poll, &l_probe.super, QP21_POLL_SIG, 0U);
    QActive_setAttr(&l_probe.super, TASK_NAME_ATTR, "probe");
    QActive_start(&l_probe.super, PRIO_SPEC(QP21_PROBE_QP, AO_PRIO_STORAGE), l_probeQSto, Q_DIM(l_probeQSto),
                  l_probeStk, sizeof(l_probeStk), (void *)0);

    h = xTaskCreateStatic(&hog_task, "hog", Q_DIM(l_hogStk), NULL, PRIO_CAMERA + 1U, l_hogStk, &l_hogTcb);
    configASSERT(h != NULL);
    printf("QP21 holder=qp%u/rtos%u hog=rtos%u probe=qp%u/rtos%u flash=rtos%u\r\n", (unsigned)QP21_HOLDER_QP,
           (unsigned)PRIO_CAMERA, (unsigned)(PRIO_CAMERA + 1U), (unsigned)QP21_PROBE_QP,
           (unsigned)AO_PRIO_STORAGE, (unsigned)AO_PRIO_FLASH);
}

#elif (QP_SCENARIO == 22)

static void scenario_start(void)
{
    printf("QP22 env_stack_words=%u\r\n", (unsigned)TBD_STACK_ENV_WORDS);
}

#elif (QP_SCENARIO == 23)

/* ======================================================================================
 * 23. Голодування AO (§9.2 п. 3; ЛР4 — OS-3)
 *
 *   Busy  AO, QP 10, FreeRTOS 10 — вище за всі AO. Через 30 с після старту — TBD_QP23_WINDOWS
 *         вікон по QP23_WINDOW_MS (A — 100 мс, B — 1 с) з паузою 1 с. У вікні кожен крок — коротка
 *         робота і новий пост собі: задача Busy не блокується, жоден AO нижче не виконується.
 *         Переривання працюють: часові події й фронти стають у черги AO. Межі вікна — мітки
 *         busy_start / busy_end.
 * Очікування: A — після вікна черги розбираються, без перезапуску. B — періодична часова подія
 * переповнює чергу AO і QP зупиняє систему в Q_onError (qf_port). Найчастіша періодична подія —
 * SEC_TICK AO Security (20 мс, черга 12 → ≈ 240 мс голодування).
 * ====================================================================================== */

#ifndef QP23_WINDOW_MS
#error "QP-23: збірка задає -DQP23_WINDOW_MS=100U (A) або 1000U (B)"
#endif

#define QP23_BUSY_QP          10U
#define QP23_BUSY_RTOS        AO_TASK_PRIO_CAPTURE   /* 10: найвищий рівень FreeRTOS, вище за Buttons (9) */
#define QP23_START_MS         30000U
#define TBD_QP23_WINDOWS      10U
#define QP23_GAP_MS           1000U
#define TBD_QP23_STEP_US      50U    /* робота одного кроку RTC */

enum
{
    QP23_START_SIG = MAX_SIG,   /* часова: наступне вікно */
    QP23_STEP_SIG               /* статична, пост собі */
};

typedef struct
{
    QActive  super;
    QTimeEvt next;
    uint32_t window;
    uint32_t t0_ms;
    uint32_t steps;
} Busy;

static Busy        l_busy;
static QEvtPtr     l_busyQSto[4];
static StackType_t l_busyStk[256];
static QEvt const  l_stepEvt = QEVT_INITIALIZER(QP23_STEP_SIG);

static QState Busy_idle(Busy *me, QEvt const *e);
static QState Busy_running(Busy *me, QEvt const *e);

static QState Busy_initial(Busy *me, void const *par)
{
    (void)par;
    QTimeEvt_armX(&me->next, MS(QP23_START_MS), 0U);
    return Q_TRAN(&Busy_idle);
}

static QState Busy_idle(Busy *me, QEvt const *e)
{
    switch (e->sig)
    {
        case QP23_START_SIG:
            if (me->window >= TBD_QP23_WINDOWS)
            {
                printf("QP23 done windows=%u window_ms=%u\r\n", (unsigned)TBD_QP23_WINDOWS,
                       (unsigned)QP23_WINDOW_MS);
                return Q_HANDLED();
            }
            return Q_TRAN(&Busy_running);
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Busy_running(Busy *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->t0_ms = Platform_Millis();   /* TIM11 рахує в ISR і під голодуванням */
            me->steps = 0U;
            PROBE_ON(PLATFORM_PROBE_LOOP);
            Evt_LogArg("busy_start", me->window);
            QACTIVE_POST(&me->super, &l_stepEvt, me);
            return Q_HANDLED();
        case Q_EXIT_SIG:
            Evt_LogArg("busy_end", me->window);
            PROBE_OFF(PLATFORM_PROBE_LOOP);
            me->window++;
            QTimeEvt_armX(&me->next, MS(QP23_GAP_MS), 0U);
            return Q_HANDLED();
        case QP23_STEP_SIG:
            spin_us(TBD_QP23_STEP_US);
            me->steps++;
            if ((uint32_t)(Platform_Millis() - me->t0_ms) >= QP23_WINDOW_MS)
            {
                return Q_TRAN(&Busy_idle);
            }
            QACTIVE_POST(&me->super, &l_stepEvt, me);
            return Q_HANDLED();
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static void scenario_start(void)
{
    QActive_ctor(&l_busy.super, Q_STATE_CAST(&Busy_initial));
    QTimeEvt_ctorX(&l_busy.next, &l_busy.super, QP23_START_SIG, 0U);
    QActive_setAttr(&l_busy.super, TASK_NAME_ATTR, "Busy");
    QActive_start(&l_busy.super, PRIO_SPEC(QP23_BUSY_QP, QP23_BUSY_RTOS), l_busyQSto, Q_DIM(l_busyQSto),
                  l_busyStk, sizeof(l_busyStk), (void *)0);
    printf("QP23 busy=qp%u/rtos%u window_ms=%u windows=%u start_ms=%u\r\n", (unsigned)QP23_BUSY_QP,
           (unsigned)QP23_BUSY_RTOS, (unsigned)QP23_WINDOW_MS, (unsigned)TBD_QP23_WINDOWS,
           (unsigned)QP23_START_MS);
}

#elif (QP_SCENARIO == 26)

static void scenario_start(void)
{
}

/* Хук тіку (ISR SysTick): кожен тік перемикає PB0 — частоту тіку видно на аналізаторі */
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

#elif (QP_SCENARIO == 35) && defined(QP_SCN_POOL_TINY)

/* ======================================================================================
 * 35 A. Вичерпання пулу (§9.3 п. 5): малий пул з 1 блоку (QP_SCN_POOL_TINY). Q_onError знає лише
 * модуль і номер (qf_dyn), а не подію. Тому збірка лінкується з --wrap=QF_newX_: кожен Q_NEW з
 * коду прошивки проходить тут і запам'ятовує сигнал, а рядок FATAL отримує поля
 *     FATAL q_error module=qf_dyn id=<n> sig=<номер> name=<ім'я сигналу>
 * (зауваження до L02). Подій з ISR (QF_newXFromISR_) обгортка не бачить — у 35 A їх немає.
 * ====================================================================================== */

QEvt *__real_QF_newX_(uint_fast16_t const evtSize, uint_fast16_t const margin, enum_t const sig);
QEvt *__wrap_QF_newX_(uint_fast16_t const evtSize, uint_fast16_t const margin, enum_t const sig);

static volatile enum_t l_lastSig = -1;

QEvt *__wrap_QF_newX_(uint_fast16_t const evtSize, uint_fast16_t const margin, enum_t const sig)
{
    l_lastSig = sig;   /* до виклику: якщо пул порожній, Q_onError прочитає саме цей сигнал */
    return __real_QF_newX_(evtSize, margin, sig);
}

static char const *sig_name(enum_t sig)
{
    switch (sig)
    {
        case BUS_REQ_SIG:    return "BUS_REQ";
        case BUS_DONE_SIG:   return "BUS_DONE";
        case FLASH_REQ_SIG:  return "FLASH_REQ";
        case FLASH_DONE_SIG: return "FLASH_DONE";
        case LOG_SIG:        return "LOG";
        case LOG_ID_SIG:     return "LOG_ID";
        case LOG_CMD_SIG:    return "LOG_CMD";
        case CMD_DONE_SIG:   return "CMD_DONE";
        default:             return "?";
    }
}

void QpScenario_FatalExtra(void)
{
    enum_t const sig = l_lastSig;

    AppRtos_FatalPuts(" sig=");
    AppRtos_FatalPutu((unsigned)sig);
    AppRtos_FatalPuts(" name=");
    AppRtos_FatalPuts(sig_name(sig));
}

static void scenario_start(void)
{
}

#elif (QP_SCENARIO == 35) && defined(QP_SCN_ISR_POOL_ONE)

/* ======================================================================================
 * 35 B. Вичерпання пулу з ISR (§9.3 п. 5): пул звичайний, але пробудження Buttons з EXTI береться з
 * малого пулу через Q_NEW_X_FROM_ISR із запасом «усі блоки мінус один» (bsp.c, scn_button_evt) —
 * кнопкам доступний один блок і лише тоді, коли пул вільний. Без місця Q_NEW_X_FROM_ISR повертає NULL
 * (не Q_onError), ISR будить Buttons статичною подією, фронт лишається в кільці. Задача qp35 кожні
 * 10 с друкує рядок з лічильниками:
 *     QP35B isr_new_ok=<n> isr_new_null=<n> key_lost=<n> key_burst=<n>
 * ====================================================================================== */

#define QP35B_PERIOD_MS  10000U

extern volatile uint32_t BSP_ScnIsrNewOk;
extern volatile uint32_t BSP_ScnIsrNewNull;

static StaticTask_t l_qp35Tcb;
static StackType_t  l_qp35Stk[256] __attribute__((aligned(8)));

static void qp35_task(void *arg)
{
    TickType_t last;

    (void)arg;
    last = xTaskGetTickCount();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(QP35B_PERIOD_MS));
        printf("QP35B isr_new_ok=%lu isr_new_null=%lu key_lost=%lu key_burst=%lu\r\n",
               (unsigned long)BSP_ScnIsrNewOk, (unsigned long)BSP_ScnIsrNewNull,
               (unsigned long)Platform_KeyLost(), (unsigned long)Platform_KeyBurst());
    }
}

static void scenario_start(void)
{
    TaskHandle_t h = xTaskCreateStatic(&qp35_task, "qp35", Q_DIM(l_qp35Stk), NULL, PRIO_CAMERA + 1U,
                                       l_qp35Stk, &l_qp35Tcb);

    configASSERT(h != NULL);
    printf("QP35B button_pool=margin_all_but_one period_ms=%u\r\n", (unsigned)QP35B_PERIOD_MS);
}

#elif (QP_SCENARIO == 36)

/* ======================================================================================
 * 36. Неочікувана подія (§9.3 п. 6): тайм-аут кадру в Lock (CAM_TIMEOUT) — 200 мс, коротший за
 * зйомку (≈ 1,9 с разом із записом), і Lock не шле Camera CANCEL (QP_SCN_CAM_NO_CANCEL). Lock записує
 * PHOTO_ERR arg=<SL_CAM_ERR_TIMEOUT> і повертається в armed; Camera доводить кадр до кінця, і її
 * CAPTURE_DONE приходить уже в armed — Lock його відкидає (DIAG name=camlink unknown=). Кадр у Flash
 * записаний, але на нього не посилається жоден запис журналу.
 * ====================================================================================== */

#include "sl_camera_link.h"

static void scenario_start(void)
{
    printf("QP36 cam_timeout_ms=%u photo_err_timeout_arg=%u cancel=0\r\n", (unsigned)TBD_CAM_RESULT_TIMEOUT_MS,
           (unsigned)SL_CAM_ERR_TIMEOUT);
}

#elif (QP_SCENARIO == 33) && defined(QP_SCN_CAMERA_ONE_STEP)

/* ======================================================================================
 * 33 A. Довгий RTC-крок (§9.3 п. 3): Camera знімає кадр одним кроком (усі лінії ≈ 1 с, без вікна
 * зйомки, пріоритет не піднімається, PB2 на час кроку). CAM_TIMEOUT Lock — 200 мс: CANCEL приходить
 * посеред кадру, а Camera обробляє його лише після кінця кроку — пара cam_cancel → cam_stopped.
 * ====================================================================================== */

#include "sl_camera_link.h"

static void scenario_start(void)
{
    printf("QP33A camera_one_step=1 cam_timeout_ms=%u\r\n", (unsigned)TBD_CAM_RESULT_TIMEOUT_MS);
}

#elif (QP_SCENARIO == 33) && defined(QP_SCN_LOCK_WORK_MS)

/* ======================================================================================
 * 33 B. Довгий RTC-крок (§9.3 п. 3): Security кожні 100 мс шле Lock тестову подію QP_SAMPLE, на якій
 * Lock працює QP_SCN_LOCK_WORK_MS (30 мс) без блокування (ao_security.c, ao_lock.c). LOCK_REQ від
 * Buttons чекає в черзі Lock до кінця кроку: STAT name=evq_wait max, пара btn_b1_press → fsm_lock_request.
 * ====================================================================================== */

static void scenario_start(void)
{
    printf("QP33B lock_work_ms=%u sample_ms=100\r\n", (unsigned)QP_SCN_LOCK_WORK_MS);
}

#elif (QP_SCENARIO == 31)

/* ======================================================================================
 * 31. М'ютекс проти AO-власника ресурсу (§9.3 п. 1) — головний сценарій.
 *   A  QP-31-mutex      I2cBus не використовується: Security, Env і Camera ходять на I²C у своїй задачі
 *                       під м'ютексом mI2c (ao_i2cbus.c, direct_req — свідомий виняток з п. 4.1); Env
 *                       тримає м'ютекс на все вимірювання BMP180 (ao_env.c, scn_hold / scn_release);
 *   B  QP-31-mutex-inv  A + задача hog (FreeRTOS 4: між Env 2 і Security 7) — 300 мс CPU щосекунди;
 *   C  QP-31-owner-inv  звичайна прошивка ЛР5 (шина через I2cBus, пр. 8) + та сама hog.
 * Рядок раз на 10 с (очікування шини в клієнті від запиту до BUS_DONE: з м'ютексом — разом з ним):
 *     QP31 sec_wait_max_us=<n> sec_wait_avg_us=<n> sec_n=<n> env_wait_max_us=<n> env_wait_avg_us=<n> lock_timeouts=<n>
 * ====================================================================================== */

#include "ao_env.h"
#include "ao_security.h"
#include "platform_os.h"

#ifndef QP_SCN_I2C_MUTEX
#define QP_SCN_I2C_MUTEX  0
#endif
#ifndef QP_SCN_HOG
#define QP_SCN_HOG        0
#endif

#define QP31_HOG_PRIO          4U       /* між Env (2) і Security (7), нижче за I2cBus (8) */
#define TBD_QP31_HOG_PERIOD_MS 1000U
#define TBD_QP31_HOG_BURST_MS  300U
#define QP31_REPORT_MS         10000U

#if (QP_SCN_I2C_MUTEX != 0)
bool QpScn_I2cLock(void)
{
    return platform_os_lock(PLATFORM_LOCK_I2C, TBD_I2C_MUTEX_MS);
}

void QpScn_I2cUnlock(void)
{
    platform_os_unlock(PLATFORM_LOCK_I2C);
}
#endif

static StaticTask_t l_hogTcb;
static StackType_t  l_hogStk[256] __attribute__((aligned(8)));
static StaticTask_t l_repTcb;
static StackType_t  l_repStk[256] __attribute__((aligned(8)));

static void hog_task(void *arg)
{
    TickType_t last;

    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(QP_SCN_START_MS));
    last = xTaskGetTickCount();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TBD_QP31_HOG_PERIOD_MS));
        PROBE_ON(PLATFORM_PROBE_LOOP);
        spin_us(TBD_QP31_HOG_BURST_MS * 1000U);
        PROBE_OFF(PLATFORM_PROBE_LOOP);
    }
}

static void report_task(void *arg)
{
    TickType_t last;

    (void)arg;
    last = xTaskGetTickCount();
    for (;;)
    {
        security_stats_t sec;
        env_stats_t      env;

        vTaskDelayUntil(&last, pdMS_TO_TICKS(QP31_REPORT_MS));
        Security_Stats(&sec);
        Env_stats(&env);
        printf("QP31 sec_wait_max_us=%lu sec_wait_avg_us=%lu sec_n=%lu env_wait_max_us=%lu env_wait_avg_us=%lu "
               "lock_timeouts=%lu\r\n",
               (unsigned long)sec.bus_wait.max_us,
               (unsigned long)((sec.bus_wait.count != 0U) ? (sec.bus_wait.sum_us / sec.bus_wait.count) : 0U),
               (unsigned long)sec.bus_wait.count, (unsigned long)env.bus_wait_max_us,
               (unsigned long)env.bus_wait_avg_us, (unsigned long)platform_os_lock_timeouts(PLATFORM_LOCK_I2C));
    }
}

static void scenario_start(void)
{
    TaskHandle_t h;

    if (QP_SCN_HOG != 0)
    {
        h = xTaskCreateStatic(&hog_task, "hog", Q_DIM(l_hogStk), NULL, QP31_HOG_PRIO, l_hogStk, &l_hogTcb);
        configASSERT(h != NULL);
    }
    h = xTaskCreateStatic(&report_task, "qp31", Q_DIM(l_repStk), NULL, PRIO_CAMERA + 1U, l_repStk, &l_repTcb);
    configASSERT(h != NULL);
    printf("QP31 i2c=%s hog=%s hog_prio=%u\r\n", (QP_SCN_I2C_MUTEX != 0) ? "mutex" : "owner",
           (QP_SCN_HOG != 0) ? "on" : "off", (unsigned)QP31_HOG_PRIO);
}

#elif (QP_SCENARIO == 32) || (QP_SCENARIO == 34)

static void scenario_start(void)
{
}

#else
#error "QP_SCENARIO: 21, 22, 23, 26, 31, 32, 33, 34, 35, 36 (docs/lab_5/qp-scenarios.md §1)"
#endif

void QpScenario_Start(void)
{
    printf("QP_SCENARIO n=%d var=%s log=%s tick_hz=%u\r\n", (int)QP_SCENARIO, QP_VARIANT_NAME,
           QP_SCENARIO_NAME, (unsigned)configTICK_RATE_HZ);
    scenario_start();
}

#endif /* QP_SCENARIO */
