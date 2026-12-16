/**
  ******************************************************************************
  * @file    ao_storage.c
  * @brief   ЛР5: AO Storage (див. ao_storage.h). Діаграма — docs/statecharts/storage.puml.
  *
  *          Стани показують, чого AO чекає (відповіді, готовності мікросхеми, місця в
  *          Console), а step — який крок роботи наступний. Робота (запис, вивід журналу,
  *          стендова команда) — послідовність кроків в advance().
  ******************************************************************************
  */
#include "ao_storage.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ao_log.h"
#include "flash_client.h"
#include "platform.h"
#include "stand_test.h"
#include "storage.h"

Q_DEFINE_THIS_MODULE("ao_storage")

/* Сценарій 9.3.2: замість стану polling — цикл з блокуванням в обробнику. 0 — робоча прошивка */
#ifndef QP_SCN_STORAGE_BLOCK
#define QP_SCN_STORAGE_BLOCK  0
#endif

#define BENCH_EVENTS  100U            /* FR-08: 100 послідовних подій */
#define NO_PAGE       0xFFFFFFFFUL

typedef enum
{
    STEP_NONE = 0,

    /* запис однієї події */
    REC_BEGIN,          /* стерти сектор, якщо треба */
    REC_ERASE_CHECK,    /* читати місце запису: мікросхема відповість, коли стирання скінчиться */
    REC_ERASE_DONE,
    REC_PROGRAM,
    REC_READ_BACK,
    REC_VERIFY,
    REC_END,
    REC_ERR_LINE,
    REC_EVT_LINE,

    /* d: вивід журналу; e: читання тестових записів назад */
    SCAN_NEXT,
    SCAN_PAGE,
    SCAN_END,

    /* e: 100 тестових записів */
    BENCH_NEXT,
    BENCH_REPORT,

    /* z: зіпсувати останній запис */
    CORRUPT_READ,
    CORRUPT_WRITE,
    CORRUPT_END,

    /* LOG ERASE */
    FORMAT_ERASE,
    FORMAT_SUPERBLOCK,
    FORMAT_READ_BACK,
    FORMAT_CHECK,
    FORMAT_END,

    STEP_DONE
} step_t;

/* Чого AO чекає після кроку */
typedef enum
{
    WAIT_FLASH = 0,     /* відправлено FLASH_REQ */
    WAIT_CONSOLE,       /* рядок line ще не прийнято */
    WAIT_NOTHING        /* роботу завершено */
} wait_t;

typedef struct
{
    QActive        super;
    QTimeEvt       poll;
    flash_client_t flash;
    flash_log_t   *log;
    bool           ready;                          /* журнал працює */
    uint8_t        step;                           /* step_t */

    uint32_t       next_id;                        /* номер, який отримає наступний LOG */
    uint32_t       write_id;                       /* номер запису, що піде у Flash наступним */
    bool           recalled;                       /* перша подія в черзі — LOG, уже прийнятий раніше */
    QEQueue        recs;                           /* прийняті LOG, ще не записані */
    QEvtPtr        recs_sto[STORAGE_DEFER_LEN];
    QEQueue        cmds;                           /* відкладені LOG_CMD */
    QEvtPtr        cmds_sto[4];

    char           line[AO_LOG_TEXT];              /* рядок, який треба віддати Console */

    /* запис */
    flash_log_entry_t e;
    sl_log_rec_t   rec;                            /* для рядка EVT */
    uint8_t        raw[FLASH_LOG_RECORD_SIZE];
    uint8_t        back[FLASH_LOG_RECORD_SIZE];
    uint32_t       addr;
    dev_status_t   st;
    const char    *err_op;                         /* "erase" / "append", NULL — без помилки */
    uint8_t        erase_fails;                    /* поспіль */
    bool           disabled_now;

    /* перегляд журналу */
    bool           dump_paused;
    bool           counting;                       /* true — e: рахувати тестові, false — d: друкувати */
    flash_log_iter_t it;
    uint32_t       limit_seq;                      /* записи, додані під час виводу, не показувати */
    uint32_t       page_addr;
    uint32_t       valid;
    uint32_t       damaged;
    uint32_t       first_seq;
    uint32_t       last_seq;
    bool           ordered;
    uint8_t        page[W25Q64_PAGE_SIZE];

    /* e, LOG ERASE */
    bool           bench;                          /* запис іде для команди e */
    uint32_t       t0;
    uint32_t       n;
    uint32_t       ok;
    uint32_t       erases;
    uint32_t       min_us;
    uint32_t       max_us;
    uint32_t       sum_us;

    storage_stats_t stats;
} Storage;

static Storage l_storage;
QActive * const AO_Storage = &l_storage.super;

/* Вимірювальний лічильник: росте в задачах клієнтів (методичка §4.1 п. 4) */
static volatile uint32_t s_rejected;

/* Службова команда: продовжити вивід журналу після паузи */
#define JOURNAL_RESUME  0xFFU
static LogCmdEvt const resume_evt = { QEVT_INITIALIZER(LOG_CMD_SIG), JOURNAL_RESUME };

static QState Storage_initial(Storage *me, void const *par);
static QState Storage_idle(Storage *me, QEvt const *e);
static QState Storage_off(Storage *me, QEvt const *e);
static QState Storage_busy(Storage *me, QEvt const *e);
static QState Storage_exchange(Storage *me, QEvt const *e);
static QState Storage_polling(Storage *me, QEvt const *e);
static QState Storage_reporting(Storage *me, QEvt const *e);

void Storage_AoCtor(flash_log_t *log, bool ready, uint32_t next_id)
{
    Storage * const me = &l_storage;

    Q_REQUIRE(log != NULL);
    memset(me, 0, sizeof(*me));
    s_rejected = 0U;
    QActive_ctor(&me->super, Q_STATE_CAST(&Storage_initial));
    QTimeEvt_ctorX(&me->poll, &me->super, FLASH_POLL_SIG, 0U);
    QEQueue_init(&me->recs, me->recs_sto, Q_DIM(me->recs_sto));
    QEQueue_init(&me->cmds, me->cmds_sto, Q_DIM(me->cmds_sto));
    BSP_traceDefer("Storage", &me->recs);        /* I02: DEFER у QSTAT — записи журналу */
    BSP_traceDefer("Storage_cmd", &me->cmds);    /* команди журналу (LOG ERASE, дамп) */
    FlashClient_init(&me->flash, &me->super);
    me->log = log;
    me->ready = ready;
    me->next_id = (next_id != SL_LOG_ID_NONE) ? next_id : 1U;
    me->write_id = me->next_id;
}

bool Storage_post(QActive *replyTo, uint16_t tag, const sl_log_rec_t *rec)
{
    LogEvt *r = Q_NEW_X(LogEvt, STORAGE_POOL_MARGIN, LOG_SIG);

    if (r != NULL)
    {
        r->replyTo = replyTo;
        r->tag = tag;
        r->rec = *rec;
        if (QACTIVE_POST_X(AO_Storage, &r->super, STORAGE_QUEUE_RESERVE, replyTo))
        {
            return true;
        }
    }
    s_rejected++;
    return false;
}

void Storage_stats(storage_stats_t *out)
{
    *out = l_storage.stats;
    out->dropped += s_rejected;
    out->flash_wait_max_us = l_storage.flash.wait.max_us;
    out->capture_held = l_storage.flash.held;
    out->pending = l_storage.next_id - l_storage.write_id;
    out->last_id = l_storage.next_id - 1U;
}

/* ---- допоміжне ------------------------------------------------------------------- */

static void log_id(LogEvt const *r, uint32_t seq)
{
    if (r->replyTo != NULL)
    {
        LogIdEvt *d = Q_NEW(LogIdEvt, LOG_ID_SIG);

        d->tag = r->tag;
        d->seq = seq;
        QACTIVE_POST(r->replyTo, &d->super, NULL);
    }
}

/* Прийняти LOG: номер і відповідь — зараз, запис у Flash — з черги. Подію після надсилання
 * змінювати не можна, тож номер у ній не зберігається: черга — FIFO, і write_id рахує те саме. */
static void accept(Storage *me, QEvt const *e)
{
    LogEvt const *r = Q_EVT_CAST(LogEvt);
    bool closing = (r->rec.type == (uint8_t)SL_LOG_PHOTO) || (r->rec.type == (uint8_t)SL_LOG_PHOTO_ERR);
    uint32_t used = QEQueue_getUse(&me->recs);

    if (Storage_FlashType((sl_log_type_t)r->rec.type) == 0U)
    {
        log_id(r, SL_LOG_ID_NONE);
        return;
    }
    /* Останні місця — лише для PHOTO / PHOTO_ERR, як у FIFO ЛР4 (sl_journal.h) */
    if (used >= (closing ? STORAGE_DEFER_LEN : (STORAGE_DEFER_LEN - STORAGE_DEFER_RESERVE)))
    {
        me->stats.dropped++;
        log_id(r, SL_LOG_ID_NONE);
        return;
    }
    (void)QActive_defer(&me->super, &me->recs, e);
    if (used + 1U > me->stats.defer_peak)
    {
        me->stats.defer_peak = used + 1U;
    }
    log_id(r, me->next_id);
    me->next_id++;
}

static wait_t request(Storage *me, step_t next, flash_op_t op, uint32_t addr, uint8_t *buf, uint16_t len)
{
    me->step = (uint8_t)next;
    FlashClient_request(&me->flash, op, addr, buf, len);
    return WAIT_FLASH;
}

/* Рядок до Console. false — не прийнято: він лишається в line до наступної спроби */
__attribute__((format(printf, 3, 4)))
static bool say(Storage *me, step_t next, char const *fmt, ...)
{
    va_list ap;

    me->step = (uint8_t)next;
    va_start(ap, fmt);
    (void)vsnprintf(me->line, sizeof(me->line), fmt, ap);
    va_end(ap);
    return AoLog("%s", me->line);
}

static void frame_text(uint32_t frame_id, char *out, size_t size)
{
    if (frame_id == FLASH_LOG_NO_FRAME)
    {
        (void)snprintf(out, size, "none");
    }
    else
    {
        (void)snprintf(out, size, "%lu", (unsigned long)frame_id);
    }
}

/* Запис журналу застосунку → запис у Flash (flash-layout.md, розділ 3.2; storage.c, append_locked) */
static void rec_to_entry(const sl_log_rec_t *rec, flash_log_entry_t *e)
{
    memset(e, 0, sizeof(*e));
    e->seq = rec->seq;
    e->type = Storage_FlashType((sl_log_type_t)rec->type);
    e->t_ms = rec->t_ms;
    e->frame_id = FLASH_LOG_NO_FRAME;
    if (rec->type == (uint8_t)SL_LOG_PHOTO)
    {
        e->arg = rec->ref;
        e->frame_id = rec->arg;
    }
    else if (rec->type == (uint8_t)SL_LOG_PHOTO_ERR)
    {
        e->arg = rec->ref;
        e->arg2 = rec->arg;
    }
    else
    {
        e->arg = rec->arg;
        e->arg2 = rec->ref;
    }
}

static void scan_begin(Storage *me, bool counting)
{
    me->counting = counting;
    me->limit_seq = me->log->next_seq;
    me->page_addr = NO_PAGE;
    me->valid = 0U;
    me->damaged = 0U;
    me->ordered = true;
    if (!counting)
    {
        me->first_seq = 0U;
        me->last_seq = 0U;
    }
    flash_log_iter_begin(me->log, &me->it);
    me->step = SCAN_NEXT;
}

static bool erased(const uint8_t *p, size_t len)
{
    for (size_t i = 0U; i < len; i++)
    {
        if (p[i] != 0xFFU)
        {
            return false;
        }
    }
    return true;
}

/* ---- кроки роботи ------------------------------------------------------------------ */

/* Запис події: st — результат попереднього обміну */
static wait_t advance_record(Storage *me, dev_status_t st)
{
    switch (me->step)
    {
        case REC_BEGIN:
            me->st = DEV_OK;
            me->err_op = NULL;
            me->disabled_now = false;
            if (!me->ready)
            {
                me->st = DEV_ERR_STATE;
                me->step = REC_END;
                return WAIT_NOTHING;
            }
            if (flash_log_needs_erase(me->log))
            {
                me->erases++;
                return request(me, REC_ERASE_CHECK, FLASH_OP_ERASE, flash_log_head_sector(me->log), NULL, 0U);
            }
            me->step = REC_PROGRAM;
            return WAIT_NOTHING;

        case REC_ERASE_CHECK:
            if (st == DEV_OK)
            {
                return request(me, REC_ERASE_DONE, FLASH_OP_READ, flash_log_slot_addr(me->log->head),
                               me->back, sizeof(me->back));
            }
            me->step = REC_ERASE_DONE;
            /* fall through */

        case REC_ERASE_DONE:
            if ((st == DEV_OK) && !erased(me->back, sizeof(me->back)))
            {
                st = DEV_ERR_STATE;
            }
            if (st == DEV_OK)
            {
                flash_log_erase_done(me->log);
                me->erase_fails = 0U;
                me->step = REC_PROGRAM;
                return WAIT_NOTHING;
            }
            me->st = st;
            me->err_op = "erase";
            me->stats.errors++;
            me->erase_fails++;
            if (me->erase_fails >= TBD_STORAGE_ERASE_RETRIES)
            {
                me->ready = false;      /* щоб кожен запис не чекав тайм-ауту стирання */
                me->disabled_now = true;
            }
            me->step = REC_END;
            return WAIT_NOTHING;

        case REC_PROGRAM:
            st = flash_log_append_begin(me->log, &me->e, me->raw, &me->addr);
            if (st != DEV_OK)
            {
                me->st = st;
                me->err_op = "append";
                me->stats.errors++;
                me->step = REC_END;
                return WAIT_NOTHING;
            }
            return request(me, REC_READ_BACK, FLASH_OP_PROGRAM, me->addr, me->raw, sizeof(me->raw));

        case REC_READ_BACK:
            if (st == DEV_OK)
            {
                return request(me, REC_VERIFY, FLASH_OP_READ, me->addr, me->back, sizeof(me->back));
            }
            me->step = REC_VERIFY;
            /* fall through */

        default:   /* REC_VERIFY */
            if ((st == DEV_OK) && (memcmp(me->raw, me->back, sizeof(me->raw)) != 0))
            {
                st = DEV_ERR_STATE;
            }
            flash_log_append_done(me->log, me->addr, st == DEV_OK);
            me->st = st;
            if (st != DEV_OK)
            {
                me->err_op = "append";
                me->stats.errors++;
            }
            me->step = REC_END;
            return WAIT_NOTHING;
    }
}

/* Перегляд журналу сторінками; вивід одного запису — один рядок */
static wait_t advance_scan(Storage *me, dev_status_t st)
{
    if (me->step == SCAN_PAGE)
    {
        if (st != DEV_OK)
        {
            me->it.left = 0U;
            (void)say(me, SCAN_END, "LOG,ERR,op=read,err=%s\r\n", StandTest_ErrStr(st));
            return WAIT_NOTHING;
        }
        me->step = SCAN_NEXT;
    }

    while (me->it.left > 0U)
    {
        uint32_t addr = flash_log_slot_addr(me->it.index);
        uint32_t page = addr - (addr % W25Q64_PAGE_SIZE);
        flash_log_entry_t e;
        flash_log_slot_t kind;

        /* Нові записи важливіші за вивід: поступитись, потім продовжити з цього місця */
        if (!me->counting && (QEQueue_getUse(&me->recs) > 0U))
        {
            me->dump_paused = true;
            me->step = STEP_DONE;
            return WAIT_NOTHING;
        }
        if (page != me->page_addr)
        {
            me->page_addr = page;
            return request(me, SCAN_PAGE, FLASH_OP_READ, page, me->page, sizeof(me->page));
        }

        kind = flash_log_unpack(&me->page[addr - page], &e);
        me->it.index = (me->it.index + 1U) % FLASH_LOG_CAPACITY;
        me->it.left--;
        if ((kind == FLASH_LOG_SLOT_EMPTY) ||
            ((kind == FLASH_LOG_SLOT_VALID) && (e.seq >= me->limit_seq)))
        {
            continue;
        }
        if (me->counting)
        {
            uint32_t n = e.seq - me->first_seq + 1U;

            if ((kind == FLASH_LOG_SLOT_VALID) && (e.type == FLASH_LOG_TEST) &&
                (e.seq >= me->first_seq) && (e.seq <= me->last_seq) && (e.arg == n) && (e.arg2 == ~n) &&
                (e.frame_id == FLASH_LOG_NO_FRAME))
            {
                me->valid++;
            }
            continue;
        }
        if (kind == FLASH_LOG_SLOT_DAMAGED)
        {
            me->damaged++;
            if (!say(me, SCAN_NEXT, "LOG,addr=0x%06lX,crc=bad\r\n", (unsigned long)addr))
            {
                return WAIT_CONSOLE;
            }
            continue;
        }
        if (me->valid == 0U)
        {
            me->first_seq = e.seq;
        }
        else if (e.seq <= me->last_seq)
        {
            me->ordered = false;
        }
        me->last_seq = e.seq;
        me->valid++;
        {
            char frame[12];

            frame_text(e.frame_id, frame, sizeof(frame));
            if (!say(me, SCAN_NEXT,
                     "LOG,seq=%lu,boot=%u,t_ms=%lu,type=%s,arg=%lu,arg2=%lu,frame=%s,crc=ok\r\n",
                     (unsigned long)e.seq, (unsigned)e.boot, (unsigned long)e.t_ms,
                     flash_log_type_name(e.type), (unsigned long)e.arg, (unsigned long)e.arg2, frame))
            {
                return WAIT_CONSOLE;
            }
        }
    }
    me->step = SCAN_END;
    return WAIT_NOTHING;
}

static wait_t advance_format(Storage *me, dev_status_t st)
{
    if ((me->step != FORMAT_ERASE) && (me->step != FORMAT_END) && (st != DEV_OK))
    {
        me->st = st;
        me->step = FORMAT_END;
    }
    switch (me->step)
    {
        case FORMAT_ERASE:
            if (st != DEV_OK)
            {
                me->st = st;
                me->step = FORMAT_END;
                return WAIT_NOTHING;
            }
            if (me->n < FLASH_LOG_SECTORS)
            {
                uint32_t addr = FLASH_LOG_BASE + (me->n * W25Q64_SECTOR_SIZE);

                me->n++;
                return request(me, FORMAT_ERASE, FLASH_OP_ERASE, addr, NULL, 0U);
            }
            /* Службовий сектор — останнім: обрив посередині дасть повторне форматування */
            return request(me, FORMAT_SUPERBLOCK, FLASH_OP_ERASE, FLASH_SB_ADDR, NULL, 0U);

        case FORMAT_SUPERBLOCK:
            flash_log_superblock(me->raw);
            return request(me, FORMAT_READ_BACK, FLASH_OP_PROGRAM, FLASH_SB_ADDR, me->raw, sizeof(me->raw));

        case FORMAT_READ_BACK:
            return request(me, FORMAT_CHECK, FLASH_OP_READ, FLASH_SB_ADDR, me->back, sizeof(me->back));

        case FORMAT_CHECK:
            me->st = (memcmp(me->raw, me->back, sizeof(me->raw)) == 0) ? DEV_OK : DEV_ERR_STATE;
            me->step = FORMAT_END;
            return WAIT_NOTHING;

        default:   /* FORMAT_END */
            if (me->st == DEV_OK)
            {
                flash_log_format_done(me->log);
            }
            me->erase_fails = 0U;
            me->ready = (me->st == DEV_OK);
            return say(me, STEP_DONE, "FLOG,format=%s,us=%lu,err=%s\r\n", me->ready ? "PASS" : "FAIL",
                       (unsigned long)Platform_CyclesToUs(Platform_Cycles() - me->t0),
                       StandTest_ErrStr(me->st)) ? WAIT_NOTHING : WAIT_CONSOLE;
    }
}

static wait_t advance_corrupt(Storage *me, dev_status_t st)
{
    static uint8_t zero;

    switch (me->step)
    {
        case CORRUPT_READ:
            me->addr = flash_log_slot_addr(me->log->head + FLASH_LOG_CAPACITY - 1U);
            return request(me, CORRUPT_WRITE, FLASH_OP_READ, me->addr, me->back, sizeof(me->back));

        case CORRUPT_WRITE:
            if ((st == DEV_OK) && (flash_log_unpack(me->back, &me->e) != FLASH_LOG_SLOT_VALID))
            {
                return say(me, STEP_DONE, "FLOG,corrupt=SKIP,addr=0x%06lX,note=no_valid_record\r\n",
                           (unsigned long)me->addr) ? WAIT_NOTHING : WAIT_CONSOLE;
            }
            if (st == DEV_OK)
            {
                /* NOR скидає біти 1 → 0 без стирання: байт flags стає 0, CRC не збігається */
                zero = 0U;
                return request(me, CORRUPT_END, FLASH_OP_PROGRAM, me->addr + 3U, &zero, 1U);
            }
            /* fall through */

        default:   /* CORRUPT_END */
            if (st != DEV_OK)
            {
                return say(me, STEP_DONE, "FLOG,corrupt=FAIL,addr=0x%06lX,err=%s\r\n",
                           (unsigned long)me->addr, StandTest_ErrStr(st)) ? WAIT_NOTHING : WAIT_CONSOLE;
            }
            return say(me, STEP_DONE, "FLOG,corrupt=DONE,addr=0x%06lX,seq=%lu\r\n",
                       (unsigned long)me->addr, (unsigned long)me->e.seq) ? WAIT_NOTHING : WAIT_CONSOLE;
    }
}

static void bench_record(Storage *me)
{
    uint32_t i = me->n + 1U;

    memset(&me->e, 0, sizeof(me->e));
    me->e.seq = me->write_id++;
    me->e.type = FLASH_LOG_TEST;
    me->e.t_ms = Platform_Millis();
    me->e.arg = i;
    me->e.arg2 = ~i;
    me->e.frame_id = FLASH_LOG_NO_FRAME;
    me->t0 = Platform_Cycles();
    me->step = REC_BEGIN;
}

static void bench_account(Storage *me)
{
    uint32_t us = Platform_CyclesToUs(Platform_Cycles() - me->t0);

    if (me->n == 0U)
    {
        me->first_seq = me->e.seq;
        me->min_us = us;
    }
    me->last_seq = me->e.seq;
    me->min_us = (us < me->min_us) ? us : me->min_us;
    me->max_us = (us > me->max_us) ? us : me->max_us;
    me->sum_us += us;
    me->ok += (me->st == DEV_OK) ? 1U : 0U;
    me->n++;
}

/* Виконати кроки, доки не треба чекати. Між двома обмінами — мікросекунди роботи */
static wait_t advance(Storage *me, dev_status_t st)
{
    for (;;)
    {
        wait_t w = WAIT_NOTHING;

        switch (me->step)
        {
            case REC_BEGIN:
            case REC_ERASE_CHECK:
            case REC_ERASE_DONE:
            case REC_PROGRAM:
            case REC_READ_BACK:
            case REC_VERIFY:
                w = advance_record(me, st);
                break;

            case REC_END:
                if (me->bench)
                {
                    bench_account(me);
                    me->step = BENCH_NEXT;
                    break;
                }
                if (me->st == DEV_OK)
                {
                    me->stats.stored++;
                }
                else
                {
                    me->stats.unsaved++;
                }
                me->step = (me->err_op != NULL) ? REC_ERR_LINE : REC_EVT_LINE;
                break;

            case REC_ERR_LINE:
                if (me->disabled_now)
                {
                    w = say(me, REC_EVT_LINE, "LOG,ERR,op=erase,err=%s,attempt=%u\r\nLOG,ERR,op=disable\r\n",
                            StandTest_ErrStr(me->st), (unsigned)me->erase_fails) ? WAIT_NOTHING : WAIT_CONSOLE;
                }
                else if (me->err_op[0] == 'e')
                {
                    w = say(me, REC_EVT_LINE, "LOG,ERR,op=erase,err=%s,attempt=%u\r\n",
                            StandTest_ErrStr(me->st), (unsigned)me->erase_fails) ? WAIT_NOTHING : WAIT_CONSOLE;
                }
                else
                {
                    w = say(me, REC_EVT_LINE, "LOG,ERR,op=append,seq=%lu,err=%s\r\n",
                            (unsigned long)me->rec.seq, StandTest_ErrStr(me->st)) ? WAIT_NOTHING : WAIT_CONSOLE;
                }
                break;

            case REC_EVT_LINE:
            {
                char ref[20] = "";

                if (me->rec.ref != 0U)
                {
                    (void)snprintf(ref, sizeof(ref), ",ref=%lu", (unsigned long)me->rec.ref);
                }
                w = say(me, STEP_DONE, "EVT,id=%lu,t_ms=%lu,name=%s,arg=%lu%s,flash=%s\r\n",
                        (unsigned long)me->rec.seq, (unsigned long)me->rec.t_ms,
                        SmartLock_LogTypeName((sl_log_type_t)me->rec.type), (unsigned long)me->rec.arg, ref,
                        (me->st == DEV_OK) ? "ok" : "err") ? WAIT_NOTHING : WAIT_CONSOLE;
                break;
            }

            case SCAN_NEXT:
            case SCAN_PAGE:
                w = advance_scan(me, st);
                break;

            case SCAN_END:
                if (me->counting)
                {
                    bool pass = (me->valid == BENCH_EVENTS) &&
                                ((me->last_seq - me->first_seq + 1U) == BENCH_EVENTS);

                    w = say(me, STEP_DONE, "FLOG,readback=%s,match=%lu,of=%u\r\n", pass ? "PASS" : "FAIL",
                            (unsigned long)me->valid, (unsigned)BENCH_EVENTS) ? WAIT_NOTHING : WAIT_CONSOLE;
                }
                else
                {
                    w = say(me, STEP_DONE,
                            "LOG,SUMMARY,valid=%lu,damaged=%lu,empty=%lu,first_seq=%lu,last_seq=%lu,"
                            "order=%s,boot=%u\r\n",
                            (unsigned long)me->valid, (unsigned long)me->damaged,
                            (unsigned long)(FLASH_LOG_CAPACITY - me->valid - me->damaged),
                            (unsigned long)me->first_seq, (unsigned long)me->last_seq,
                            me->ordered ? "ok" : "bad", (unsigned)me->log->boot) ? WAIT_NOTHING : WAIT_CONSOLE;
                }
                break;

            case BENCH_NEXT:
                if (me->n < BENCH_EVENTS)
                {
                    bench_record(me);
                    break;
                }
                me->bench = false;
                w = say(me, BENCH_REPORT,
                        "FLOG,test=%u,ok=%lu,first_seq=%lu,last_seq=%lu,erases=%lu,"
                        "min_us=%lu,avg_us=%lu,max_us=%lu,last=%s\r\n",
                        (unsigned)BENCH_EVENTS, (unsigned long)me->ok, (unsigned long)me->first_seq,
                        (unsigned long)me->last_seq, (unsigned long)me->erases, (unsigned long)me->min_us,
                        (unsigned long)(me->sum_us / BENCH_EVENTS), (unsigned long)me->max_us,
                        StandTest_ErrStr(me->st)) ? WAIT_NOTHING : WAIT_CONSOLE;
                break;

            case BENCH_REPORT:
                scan_begin(me, true);
                break;

            case CORRUPT_READ:
            case CORRUPT_WRITE:
            case CORRUPT_END:
                w = advance_corrupt(me, st);
                break;

            case FORMAT_ERASE:
            case FORMAT_SUPERBLOCK:
            case FORMAT_READ_BACK:
            case FORMAT_CHECK:
            case FORMAT_END:
                w = advance_format(me, st);
                break;

            default:   /* STEP_DONE, STEP_NONE */
                me->step = STEP_NONE;
                return WAIT_NOTHING;
        }
        if (w != WAIT_NOTHING)
        {
            return w;
        }
        st = DEV_OK;   /* результат обміну спожито попереднім кроком */
    }
}

/* ---- початок роботи --------------------------------------------------------------- */

static wait_t start_record(Storage *me, LogEvt const *r)
{
    me->rec = r->rec;
    me->rec.seq = me->write_id++;
    me->bench = false;
    rec_to_entry(&me->rec, &me->e);
    me->step = REC_BEGIN;
    return advance(me, DEV_OK);
}

static wait_t start_command(Storage *me, uint8_t cmd)
{
    static const char key[] = { 'd', 'e', 'z' };

    if (cmd == JOURNAL_ERASE)
    {
        flash_log_format_begin(me->log);
        me->n = 0U;
        me->st = DEV_OK;
        me->t0 = Platform_Cycles();
        me->step = FORMAT_ERASE;
        return advance(me, DEV_OK);
    }
    if (!me->ready)
    {
        me->dump_paused = false;
        if (cmd >= sizeof(key))
        {
            return WAIT_NOTHING;
        }
        return say(me, STEP_DONE, "FLOG,cmd=%c,err=state\r\n", key[cmd]) ? WAIT_NOTHING : WAIT_CONSOLE;
    }
    switch (cmd)
    {
        case JOURNAL_DUMP:
            scan_begin(me, false);
            break;
        case JOURNAL_RESUME:
            if (!me->dump_paused)
            {
                return WAIT_NOTHING;   /* повтор: вивід уже продовжено */
            }
            me->dump_paused = false;
            me->page_addr = NO_PAGE;   /* сторінку могли переписати */
            me->step = SCAN_NEXT;
            break;
        case JOURNAL_BENCH:
            me->n = 0U;
            me->ok = 0U;
            me->erases = 0U;
            me->max_us = 0U;
            me->sum_us = 0U;
            me->bench = true;
            me->next_id += BENCH_EVENTS;   /* номери тестових — підряд; LOG під час роботи йдуть далі */
            me->step = BENCH_NEXT;
            break;
        default:   /* JOURNAL_CORRUPT */
            me->step = CORRUPT_READ;
            break;
    }
    return advance(me, DEV_OK);
}

/* Наступна робота: прийняті записи, потім перерваний вивід, потім команди. recall ставить подію
 * на ПОЧАТОК власної черги, тож recalled стосується саме наступної події. */
static void next_work(Storage *me)
{
    me->recalled = QActive_recall(&me->super, &me->recs);
    if (me->recalled)
    {
        return;
    }
    if (me->dump_paused)
    {
        QACTIVE_POST(&me->super, &resume_evt.super, &me->super);
        return;
    }
    (void)QActive_recall(&me->super, &me->cmds);
}

/* ---- машина станів ------------------------------------------------------------------ */

/* Вікно зйомки (CAPTURE_WIN_OPEN / CLOSE): у будь-якому стані Flash не чіпаємо до кінця вікна.
 * Записи тим часом приймаються в чергу відкладених, як FIFO журналу ЛР4 (capture_gate.h) */
static void capture_window(Storage *me, QEvt const *e)
{
    FlashClient_hold(&me->flash, e->sig == CAPTURE_WIN_OPEN_SIG);
}

static QState Storage_initial(Storage *me, void const *par)
{
    Q_UNUSED_PAR(par);
    QActive_subscribe(&me->super, CAPTURE_WIN_OPEN_SIG);
    QActive_subscribe(&me->super, CAPTURE_WIN_CLOSE_SIG);
    if (me->ready)
    {
        return Q_TRAN(&Storage_idle);
    }
    return Q_TRAN(&Storage_off);
}

static QState Storage_idle(Storage *me, QEvt const *e)
{
    wait_t w;

    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            next_work(me);
            return Q_HANDLED();

        case LOG_SIG:
            if (!me->recalled)
            {
                accept(me, e);
                next_work(me);
                return Q_HANDLED();
            }
            me->recalled = false;
            w = start_record(me, Q_EVT_CAST(LogEvt));
            break;

        case LOG_CMD_SIG:
            w = start_command(me, Q_EVT_CAST(LogCmdEvt)->cmd);
            break;

        case CAPTURE_WIN_OPEN_SIG:
        case CAPTURE_WIN_CLOSE_SIG:
            capture_window(me, e);
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
    if (w == WAIT_FLASH)
    {
        return Q_TRAN(&Storage_exchange);
    }
    if (w == WAIT_CONSOLE)
    {
        return Q_TRAN(&Storage_reporting);
    }
    next_work(me);
    return Q_HANDLED();
}

static QState Storage_off(Storage *me, QEvt const *e)
{
    wait_t w;

    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            next_work(me);
            return Q_HANDLED();

        case LOG_SIG:
            if (!me->recalled)
            {
                accept(me, e);
                next_work(me);
                return Q_HANDLED();
            }
            me->recalled = false;
            w = start_record(me, Q_EVT_CAST(LogEvt));
            break;

        case LOG_CMD_SIG:
            w = start_command(me, Q_EVT_CAST(LogCmdEvt)->cmd);
            break;

        case CAPTURE_WIN_OPEN_SIG:
        case CAPTURE_WIN_CLOSE_SIG:
            capture_window(me, e);
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
    if (w == WAIT_FLASH)
    {
        return Q_TRAN(&Storage_exchange);   /* лише LOG ERASE: спроба оживити журнал */
    }
    if (w == WAIT_CONSOLE)
    {
        return Q_TRAN(&Storage_reporting);
    }
    next_work(me);
    return Q_HANDLED();
}

static QState Storage_busy(Storage *me, QEvt const *e)
{
    switch (e->sig)
    {
        case LOG_SIG:
            accept(me, e);
            me->stats.deferred++;
            return Q_HANDLED();

        case LOG_CMD_SIG:
            /* Продовження виводу не відкладаємо: його знову надішле вхід в idle */
            if (Q_EVT_CAST(LogCmdEvt)->cmd != JOURNAL_RESUME)
            {
                (void)QActive_defer(&me->super, &me->cmds, e);   /* зайва команда поспіль губиться */
            }
            return Q_HANDLED();

        case CAPTURE_WIN_OPEN_SIG:
        case CAPTURE_WIN_CLOSE_SIG:
            capture_window(me, e);
            return Q_HANDLED();

        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Storage_exchange(Storage *me, QEvt const *e)
{
    switch (e->sig)
    {
        case FLASH_DONE_SIG:
        {
            dev_status_t st = DEV_OK;
            flash_res_t res = FlashClient_done(&me->flash, Q_EVT_CAST(FlashDoneEvt), &st);
            wait_t w;

            if (res == FLASH_RES_STALE)
            {
                return Q_HANDLED();
            }
            if (res == FLASH_RES_BUSY)
            {
                if (QP_SCN_STORAGE_BLOCK != 0)
                {
                    /* Навмисно неправильно: AO стоїть в обробнику, його черга росте */
                    Platform_DelayMs(1U);
                    FlashClient_retry(&me->flash);
                    return Q_HANDLED();
                }
                return Q_TRAN(&Storage_polling);
            }
            w = advance(me, st);
            if (w == WAIT_FLASH)
            {
                return Q_HANDLED();
            }
            if (w == WAIT_CONSOLE)
            {
                return Q_TRAN(&Storage_reporting);
            }
            if (me->ready)
            {
                return Q_TRAN(&Storage_idle);
            }
            return Q_TRAN(&Storage_off);
        }

        default:
            return Q_SUPER(&Storage_busy);
    }
}

static QState Storage_polling(Storage *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->poll, MS(TBD_FLASH_POLL_MS), 0U);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->poll);
            return Q_HANDLED();

        case FLASH_POLL_SIG:
            FlashClient_retry(&me->flash);
            return Q_TRAN(&Storage_exchange);

        default:
            return Q_SUPER(&Storage_busy);
    }
}

static QState Storage_reporting(Storage *me, QEvt const *e)
{
    switch (e->sig)
    {
        /* Часова подія одноразова, заводиться знову після кожного кроку: періодична за
         * голодування AO (сценарій 23 A) накидала б у чергу по FLASH_POLL щомілісекунди */
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->poll, MS(TBD_FLASH_POLL_MS), 0U);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            (void)QTimeEvt_disarm(&me->poll);
            return Q_HANDLED();

        case FLASH_POLL_SIG:
        {
            wait_t w;

            if (!AoLog("%s", me->line))
            {
                QTimeEvt_armX(&me->poll, MS(TBD_FLASH_POLL_MS), 0U);
                return Q_HANDLED();
            }
            w = advance(me, DEV_OK);
            if (w == WAIT_CONSOLE)
            {
                QTimeEvt_armX(&me->poll, MS(TBD_FLASH_POLL_MS), 0U);
                return Q_HANDLED();
            }
            if (w == WAIT_FLASH)
            {
                return Q_TRAN(&Storage_exchange);
            }
            if (me->ready)
            {
                return Q_TRAN(&Storage_idle);
            }
            return Q_TRAN(&Storage_off);
        }

        default:
            return Q_SUPER(&Storage_busy);
    }
}
