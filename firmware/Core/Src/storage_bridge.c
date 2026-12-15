/**
  ******************************************************************************
  * @file    storage_bridge.c
  * @brief   ЛР5 (H03): W25Q64 і журнал для задач ЛР4 через AO (див. storage_bridge.h).
  *
  *          Дві поштові скриньки того самого виду, що в bus_bridge.c (структура QActive
  *          лише з чергою FreeRTOS):
  *            flash    драйвер w25q64.c замість шини викликає exec(): один FLASH_REQ — одна
  *                     відповідь. Поки мікросхема зайнята, чекає сам драйвер (vTaskDelay),
  *                     а AO Flash вільний. Задачі чергуються на mSpi — лише на один обмін;
  *            журнал   SmartLock_LogEvent() шле LOG і чекає LOG_ID. Storage відповідає до
  *                     запису у Flash, тож очікування — мікросекунди. Черга задач — mLog.
  *
  *          Викликати з критичної секції не можна: задача засинає до відповіді.
  ******************************************************************************
  */
#include "storage_bridge.h"

#include <stdio.h>

#include "ao_flash.h"
#include "ao_meter.h"
#include "ao_storage.h"
#include "app.h"
#include "app_os.h"
#include "main.h"
#include "platform.h"
#include "platform_os.h"

Q_DEFINE_THIS_MODULE("storage_bridge")

typedef struct
{
    QActive  ao;
    QEvtPtr  sto[1];     /* один запит у польоті — одна відповідь */
    uint16_t tag;
} mailbox_t;

static mailbox_t  l_flash;
static mailbox_t  l_log;
static ao_meter_t l_flashWait;   /* FLASH_REQ → FLASH_DONE у задачі-клієнті; під mSpi */
static bool       l_ready;

static void mailbox_init(mailbox_t *m)
{
    m->ao.eQueue = xQueueCreateStatic(Q_DIM(m->sto), sizeof(m->sto[0]), (uint8_t *)m->sto,
                                      &m->ao.osObject.queue);
    Q_ASSERT_ID(10, m->ao.eQueue != (QueueHandle_t)0);
}

static QEvt const *mailbox_wait(mailbox_t *m, enum_t sig)
{
    QEvtPtr reply;

    (void)xQueueReceive(m->ao.eQueue, &reply, portMAX_DELAY);   /* власник відповідає завжди */
    Q_ASSERT_ID(20, reply.e->sig == (QSignal)sig);
    return reply.e;
}

static bool can_wait(void)
{
    uint32_t basepri;

    if (!l_ready || !platform_os_running())
    {
        return false;
    }
    /* BASEPRI читається ДО перевірки: Q_ASSERT_ID сам заходить у критичну секцію (qsafe.h,
     * QF_CRIT_ENTRY), і всередині неї BASEPRI піднятий завжди — перевірка падала на першому ж
     * записі журналу */
    basepri = __get_BASEPRI();
    Q_ASSERT_ID(30, basepri == 0U);   /* не з критичної секції */
    return true;
}

/* ---- W25Q64 ------------------------------------------------------------------ */

static dev_status_t flash_exec(w25q64_op_t op, uint32_t addr, uint8_t *buf, size_t len, bool *busy)
{
    static const uint8_t map[] = {
        [W25Q64_OP_READ] = FLASH_OP_READ,     [W25Q64_OP_PROGRAM] = FLASH_OP_PROGRAM,
        [W25Q64_OP_ERASE] = FLASH_OP_ERASE,   [W25Q64_OP_STATUS] = FLASH_OP_STATUS,
        [W25Q64_OP_JEDEC] = FLASH_OP_JEDEC,
    };
    FlashReqEvt        *r;
    FlashDoneEvt const *d;
    dev_status_t        st;
    ao_meter_t          w;

    *busy = false;
    if (!can_wait())
    {
        return DEV_ERR_STATE;
    }
    if (!platform_os_lock(PLATFORM_LOCK_SPI, TBD_SPI_MUTEX_MS))
    {
        return DEV_ERR_TIMEOUT;
    }
    r = Q_NEW(FlashReqEvt, FLASH_REQ_SIG);
    r->replyTo = &l_flash.ao;
    r->buf = buf;
    r->addr = addr;
    r->len = (uint16_t)len;
    r->tag = ++l_flash.tag;
    r->op = map[op];
    AoMeter_start(&l_flashWait);
    QACTIVE_POST(AO_Flash, &r->super, &l_flash.ao);

    d = (FlashDoneEvt const *)mailbox_wait(&l_flash, FLASH_DONE_SIG);
    AoMeter_stop(&l_flashWait);
    Q_ASSERT_ID(40, d->tag == l_flash.tag);
    st = d->st;
    *busy = d->busy;
    QF_gc(&d->super);
    w = l_flashWait;   /* до unlock: наступна задача перезапише мітки */
    platform_os_unlock(PLATFORM_LOCK_SPI);
    AoMeter_logPair(&w, "flash_req", "flash_done");   /* I03: лише SL_WAIT_EVT=1; задачі ЛР4 */
    return st;
}

/* Сильна версія: команда «l» (periph_check.c) не чіпає SPI2 повз AO Flash */
bool Platform_FlashOwnerJedec(uint8_t id[3])
{
    if (!l_ready || !platform_os_running())
    {
        return false;
    }
    (void)w25q64_read_jedec_id(&app_devices.flash, id);
    return true;
}

void Flash_PrintDiag(void)
{
    ao_meter_t      w;
    flash_stats_t   f;
    storage_stats_t s;

    if (!platform_os_lock(PLATFORM_LOCK_SPI, TBD_SPI_MUTEX_MS))
    {
        return;
    }
    w = l_flashWait;
    platform_os_unlock(PLATFORM_LOCK_SPI);
    Flash_stats(&f);
    Storage_stats(&s);
    printf("DIAG name=flash req=%lu busy=%lu err=%lu rejected=%lu faults=%lu wait_avg_us=%lu "
           "wait_max_us=%lu lock_timeouts=%lu capture_held=%lu storage_held=%lu wait_n=%lu\r\n",
           (unsigned long)f.requests, (unsigned long)f.busy, (unsigned long)f.errors,
           (unsigned long)f.rejected, (unsigned long)f.faults,
           (unsigned long)((w.count != 0U) ? (w.sum_us / w.count) : 0U), (unsigned long)w.max_us,
           (unsigned long)platform_os_lock_timeouts(PLATFORM_LOCK_SPI), (unsigned long)f.capture_held,
           (unsigned long)s.capture_held, (unsigned long)w.count);
}

/* ---- журнал (app_os.h) -------------------------------------------------------- */

bool App_JournalOwnerLog(uint8_t type, uint32_t arg, uint32_t ref, uint32_t *id)
{
    sl_log_rec_t rec = { 0U, Platform_Millis(), arg, ref, type };

    if (!can_wait())
    {
        return false;
    }
    *id = SL_LOG_ID_NONE;
    App_LogLock();
    if (Storage_post(&l_log.ao, ++l_log.tag, &rec))
    {
        LogIdEvt const *d = (LogIdEvt const *)mailbox_wait(&l_log, LOG_ID_SIG);

        Q_ASSERT_ID(50, d->tag == l_log.tag);
        *id = d->seq;
        QF_gc(&d->super);
    }
    App_LogUnlock();
    return true;
}

bool App_JournalOwnerCmd(app_journal_cmd_t cmd)
{
    static const uint8_t map[] = {
        [APP_JOURNAL_DUMP] = JOURNAL_DUMP,       [APP_JOURNAL_BENCH] = JOURNAL_BENCH,
        [APP_JOURNAL_CORRUPT] = JOURNAL_CORRUPT, [APP_JOURNAL_ERASE] = JOURNAL_ERASE,
    };
    LogCmdEvt *e;

    if (!can_wait())
    {
        return false;
    }
    e = Q_NEW_X(LogCmdEvt, STORAGE_POOL_MARGIN, LOG_CMD_SIG);
    if (e != NULL)
    {
        e->cmd = map[cmd];
        if (QACTIVE_POST_X(AO_Storage, &e->super, STORAGE_QUEUE_RESERVE, &l_log.ao))
        {
            return true;
        }
    }
    printf("FLOG,cmd=%u,err=busy\r\n", (unsigned)cmd);
    return true;
}

bool App_JournalOwnerStats(app_journal_stats_t *out)
{
    storage_stats_t s;

    if (!l_ready)
    {
        return false;
    }
    Storage_stats(&s);
    out->pending = s.pending;
    out->max_depth = s.defer_peak;
    out->stored = s.stored;
    out->unsaved = s.unsaved;
    out->dropped = s.dropped;
    out->last_id = s.last_id;
    return true;
}

void StorageBridge_Init(void)
{
    mailbox_init(&l_flash);
    mailbox_init(&l_log);
    app_devices.flash.exec = flash_exec;
    l_ready = true;
}
