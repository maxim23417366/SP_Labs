/**
  ******************************************************************************
  * @file    ao_flash.c
  * @brief   ЛР5: AO Flash (див. ao_flash.h). Діаграма — docs/statecharts/flash.puml.
  ******************************************************************************
  */
#include "ao_flash.h"

#include <string.h>

#include "ao_log.h"
#include "capture_gate.h"
#include "platform_os.h"

Q_DEFINE_THIS_MODULE("ao_flash")

typedef struct
{
    QActive       super;
    QTimeEvt      recover;
    QEQueue       held;      /* запити, що прийшли у вікні зйомки */
    QEvtPtr       held_sto[TBD_FLASH_HELD_LEN];
    w25q64_t     *dev;
    uint8_t       fails;     /* збоїв поспіль */
    flash_stats_t stats;
} Flash;

static Flash l_flash;
QActive * const AO_Flash = &l_flash.super;

static QState Flash_initial(Flash *me, void const *par);
static QState Flash_serving(Flash *me, QEvt const *e);
static QState Flash_fault(Flash *me, QEvt const *e);

void Flash_ctor(w25q64_t *dev)
{
    Flash * const me = &l_flash;

    Q_REQUIRE(dev != NULL);
    memset(me, 0, sizeof(*me));
    QActive_ctor(&me->super, Q_STATE_CAST(&Flash_initial));
    QTimeEvt_ctorX(&me->recover, &me->super, FLASH_RECOVER_SIG, 0U);
    QEQueue_init(&me->held, me->held_sto, Q_DIM(me->held_sto));
    BSP_traceDefer("Flash", &me->held);          /* I02: DEFER у QSTAT — запити, відкладені у вікні зйомки */
    me->dev = dev;
}

void Flash_stats(flash_stats_t *out)
{
    *out = l_flash.stats;
}

/* Один обмін. Біт BUSY перевіряється перед кожним: під час запису чи стирання
 * мікросхема мовчки ігнорує інші команди. */
static dev_status_t exchange(Flash *me, FlashReqEvt const *r, bool *busy)
{
    uint8_t sr1 = 0U;
    dev_status_t st = w25q64_read_status(me->dev, &sr1);

    *busy = false;
    if (st != DEV_OK)
    {
        return st;
    }
    if (sr1 == 0xFFU)
    {
        return DEV_ERR_ID;   /* MISO «висить»: мікросхеми немає. Інакше це виглядало б як вічний BUSY */
    }
    if ((sr1 & W25Q64_SR1_BUSY) != 0U)
    {
        *busy = true;
        return DEV_OK;
    }
    switch (r->op)
    {
        case FLASH_OP_READ:
            return (r->len > W25Q64_PAGE_SIZE) ? DEV_ERR_PARAM
                                               : w25q64_read(me->dev, r->addr, r->buf, r->len);
        case FLASH_OP_PROGRAM:
            return w25q64_start_page(me->dev, r->addr, r->buf, r->len);
        case FLASH_OP_ERASE:
            return w25q64_start_erase(me->dev, r->addr);
        case FLASH_OP_STATUS:
            return DEV_OK;
        case FLASH_OP_JEDEC:
            return w25q64_read_jedec_id(me->dev, r->buf);
        default:
            return DEV_ERR_PARAM;
    }
}

static void reply(FlashReqEvt const *r, dev_status_t st, bool busy)
{
    FlashDoneEvt *d = Q_NEW(FlashDoneEvt, FLASH_DONE_SIG);

    d->tag = r->tag;
    d->st = st;
    d->busy = busy;
    QACTIVE_POST(r->replyTo, &d->super, NULL);
}

/* Вікно зйомки: поки камера читає лінії, SPI не чіпаємо (обмін іде під призупиненим
 * планувальником, і камера не встигла б до наступної лінії). Перевіряє сам власник, а не
 * клієнти: подія CAPTURE_WIN_OPEN доходить до клієнта із запізненням (стоїть у його черзі за
 * іншими), а запит, надісланий до відкриття вікна, або запит задачі ЛР4 через міст її не
 * бачить зовсім. Прапорець (capture_gate.c) камера піднімає синхронно, ще до публікації.
 *
 * Повертає true — запит виконано (обмін зроблено, планувальник знову ввімкнено); false — вікно
 * відкрите, запит відкладено до CAPTURE_WIN_CLOSE. Перевірка і обмін — під одним призупиненням
 * планувальника: задача камери не відкриє вікно між ними. */
static bool serve_outside_capture(Flash *me, FlashReqEvt const *r, dev_status_t *st, bool *busy)
{
    bool off = platform_os_preempt_off();
    bool deferred;

    if (App_CaptureActive())
    {
        if (off)
        {
            platform_os_preempt_on();
        }
        /* Кожен клієнт тримає не більше одного запиту, тож місце є завжди */
        deferred = QActive_defer(&me->super, &me->held, &r->super);
        Q_ASSERT_ID(50, deferred);
        (void)deferred;
        me->stats.capture_held++;
        return false;
    }
    *st = exchange(me, r, busy);
    if (off)
    {
        platform_os_preempt_on();
    }
    return true;
}

/* Кінець вікна: повернути відкладені запити в чергу Flash по одному. Наступний — після
 * виконання попереднього (Flash_serving), щоб не займати чергу всіма одразу. Якщо вікно вже
 * знову відкрилось, запит знову піде у відкладені. */
static void recall_held(Flash *me)
{
    (void)QActive_recall(&me->super, &me->held);
}

static QState Flash_initial(Flash *me, void const *par)
{
    Q_UNUSED_PAR(par);
    QActive_subscribe(&me->super, CAPTURE_WIN_CLOSE_SIG);
    return Q_TRAN(&Flash_serving);
}

static QState Flash_serving(Flash *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->fails = 0U;
            return Q_HANDLED();

        case FLASH_REQ_SIG:
        {
            FlashReqEvt const *r = Q_EVT_CAST(FlashReqEvt);
            bool busy = false;
            dev_status_t st = DEV_OK;

            if (!serve_outside_capture(me, r, &st, &busy))
            {
                return Q_HANDLED();
            }
            recall_held(me);
            me->stats.requests++;
            me->stats.busy += busy ? 1U : 0U;
            reply(r, st, busy);
            if (st == DEV_OK)
            {
                me->fails = 0U;
            }
            else if (st != DEV_ERR_PARAM)   /* помилка клієнта — не збій мікросхеми */
            {
                me->stats.errors++;
                me->fails++;
                if (me->fails >= TBD_FLASH_FAILS_MAX)
                {
                    return Q_TRAN(&Flash_fault);
                }
            }
            return Q_HANDLED();
        }

        case CAPTURE_WIN_CLOSE_SIG:
            recall_held(me);
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Flash_fault(Flash *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->stats.faults++;
            (void)AoLog("FLASH,state=fault,errors=%lu\r\n", (unsigned long)me->stats.errors);
            QTimeEvt_armX(&me->recover, MS(TBD_FLASH_RECOVER_MS), MS(TBD_FLASH_RECOVER_MS));
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->recover);
            (void)AoLog("FLASH,state=serving,rejected=%lu\r\n", (unsigned long)me->stats.rejected);
            return Q_HANDLED();

        case FLASH_REQ_SIG:
            me->stats.requests++;
            me->stats.rejected++;
            reply(Q_EVT_CAST(FlashReqEvt), DEV_ERR_BUS, false);
            recall_held(me);
            return Q_HANDLED();

        case CAPTURE_WIN_CLOSE_SIG:
            recall_held(me);
            return Q_HANDLED();

        case FLASH_RECOVER_SIG:
        {
            uint8_t id[3] = { 0U, 0U, 0U };

            if (App_CaptureActive())
            {
                return Q_HANDLED();   /* SPI у вікні зйомки не чіпаємо; спробуємо за наступним тіком */
            }
            if ((w25q64_read_jedec_id(me->dev, id) == DEV_OK) &&
                (id[0] == W25Q64_JEDEC_MANUFACTURER) && (id[1] == W25Q64_JEDEC_MEMORY_TYPE) &&
                (id[2] == W25Q64_JEDEC_CAPACITY))
            {
                return Q_TRAN(&Flash_serving);
            }
            return Q_HANDLED();
        }

        default:
            return Q_SUPER(&QHsm_top);
    }
}
