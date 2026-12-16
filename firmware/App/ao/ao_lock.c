/**
  ******************************************************************************
  * @file    ao_lock.c
  * @brief   ЛР5 (K03): AO Lock — ієрархічна машина станів замка (див. ao_lock.h,
  *          docs/qp-design.md §5.1). Логіка та сама, що в sl_fsm.c / sl_camera_link.c ЛР4,
  *          але без прапорців і очікувань: стани — функції-обробники, час — QTimeEvt.
  *
  *          Відлік 15 с (FR-03) — EXIT_TIMEOUT, запускається в entry exit_delay і
  *          зупиняється в exit. Тайм-аут кадру (10 с) — CAM_TIMEOUT: він належить кадру, а не
  *          стану (кадр, запитаний у LOCKED, дописується в журнал і після CODE_OK), тому
  *          запускається при прийнятому запиті і зупиняється з результатом.
  *
  *          Журнал: LOG до Storage. ID потрібен лише тривогам (кадр посилається на запис),
  *          тому replyTo — лише в MOTION / TAMPER; решта записів — без відповіді.
  ******************************************************************************
  */
#include "ao_lock.h"

#include "ao_events.h"
#include "app_os.h"
#include "ao_storage.h"
#include "evt.h"
#include "platform.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "smartlock_hooks.h"

/* Відлік 15 с довший за тайм-аут кадру 10 с: зазвичай до повторного LOCKED кадр попередньої тривоги
 * закрито. Але запис результату може чекати повтору (журнал повний), а мітка B1 вкорочує відлік —
 * тому armed не покладається на це: photo_request() перевіряє кадр у польоті сам */
_Static_assert(SL_EXIT_DELAY_MS > TBD_CAM_RESULT_TIMEOUT_MS, "EXIT_DELAY має бути довшим за тайм-аут кадру");

/* Часова подія QP спрацьовує через N−1…N тіків від запуску (методичка §5.6): +1 тік — «не раніше ніж»
 * (FR-03: не раніше 15 с, як затримка задачі / програмний таймер ЛР4) */
#define TICKS_MIN(ms_)  (MS(ms_) + 1U)

/* Запас пулу і черги для подій від задач ЛР4: службовим подіям Lock (LOG_ID, CAPTURE_DONE,
 * часові) місце лишається завжди */
#define LOCK_POST_MARGIN  2U

/* Сценарій 9.3.6 (H06, збірка QP-36): 1 — на тайм-аут кадру Lock не шле CANCEL. Camera доводить кадр
 * до кінця, і запізнілий CAPTURE_DONE приходить уже в armed — Lock його відкидає (DIAG camlink unknown) */
#ifndef QP_SCN_CAM_NO_CANCEL
#define QP_SCN_CAM_NO_CANCEL  0
#endif

/* Сценарій 9.3.3 B (H06, збірка QP-33-lock-30ms): робота на тестовій події QP_SAMPLE від Security, мс.
 * Довгий RTC-крок без блокування: LOCK_REQ чекає в черзі Lock до кінця кроку (STAT evq_wait) */
/* Сценарій 9.3.3 A (H06, збірка QP-33-capture-one-step): мітка cam_cancel, коли Lock шле CANCEL */
#ifndef QP_SCN_CAMERA_ONE_STEP
#define QP_SCN_CAMERA_ONE_STEP  0
#endif

#ifndef QP_SCN_LOCK_WORK_MS
#define QP_SCN_LOCK_WORK_MS  0U
#endif

typedef struct
{
    QActive  super;
    QTimeEvt exitTimeout;   /* EXIT_TIMEOUT: відлік FR-03 */
    QTimeEvt camTimeout;    /* CAM_TIMEOUT: тайм-аут результату кадру або повтор запису результату */

    sl_door_t door;         /* приватна копія з останньої DOOR_*; до першої — невідомо (= відчинено) */
    uint32_t  t_start_ms;   /* початок відліку: для arg запису LOCKED */
    uint32_t  exit_ms;      /* тривалість відліку для entry exit_delay */
    uint16_t  tag;          /* tag останнього LOG з replyTo */

    /* кадр у польоті: від прийнятого запиту до запису PHOTO / PHOTO_ERR */
    uint32_t photo_id;      /* ID запису тривоги; SL_LOG_ID_NONE — кадру немає */
    bool     resolved;      /* результат є, але Storage не прийняла запис — повтор */
    uint8_t  res_type;      /* SL_LOG_PHOTO / SL_LOG_PHOTO_ERR */
    uint32_t res_arg;       /* ID кадру або sl_cam_status_t */
    uint32_t t_req_ms;      /* коли камера прийняла запит: застарілу CAM_TIMEOUT відкинути */
} Lock;

static Lock l_lock;
QActive * const AO_Lock = &l_lock.super;

/* Вимірювальні лічильники і стан для DIAG: пише лише Lock, читає STATS */
static volatile lock_stats_t s_stats;
static volatile sl_state_t   s_diag_state = SL_STATE_UNLOCKED;
static volatile bool         s_running;

static QState Lock_initial(Lock * const me, void const * const par);
static QState Lock_lock(Lock * const me, QEvt const * const e);
static QState Lock_unlocked(Lock * const me, QEvt const * const e);
static QState Lock_locking(Lock * const me, QEvt const * const e);
static QState Lock_exit_delay(Lock * const me, QEvt const * const e);
static QState Lock_waiting_door(Lock * const me, QEvt const * const e);
static QState Lock_locked(Lock * const me, QEvt const * const e);
static QState Lock_armed(Lock * const me, QEvt const * const e);
static QState Lock_alarm(Lock * const me, QEvt const * const e);

/* ---- вихідні дії ----------------------------------------------------------------- */

static QEvt const l_servoMovedEvt = QEVT_INITIALIZER(SERVO_MOVED_SIG);

static void servo_move(Lock * const me, uint32_t pulse_us)
{
    Platform_ServoSetPulseUs(pulse_us);
    /* K04: Security на час руху засувки не вірить геркону — подія, а не запис у чужі дані */
    QACTIVE_PUBLISH(&l_servoMovedEvt, &me->super);
    (void)me;   /* sender потрібен лише з QS */
}

/* Запис журналу; replyTo — лише коли потрібен ID. false — Storage не прийняла (рахує сама) */
static bool log_rec(Lock * const me, sl_log_type_t type, uint32_t arg, uint32_t ref, bool want_id)
{
    sl_log_rec_t rec = { 0U, Platform_Millis(), arg, ref, (uint8_t)type };

    if (want_id)
    {
        me->tag++;
    }
    return Storage_post(want_id ? &me->super : (QActive *)0, me->tag, &rec);
}

static void log_simple(Lock * const me, sl_log_type_t type, uint32_t arg)
{
    (void)log_rec(me, type, arg, 0U, false);
}

/* Записати результат кадру; не прийнято — повтор через TBD_CAMLINK_RETRY_MS (у ЛР4 так само:
 * рівно один PHOTO / PHOTO_ERR на подію) */
static void photo_flush(Lock * const me)
{
    if (log_rec(me, (sl_log_type_t)me->res_type, me->res_arg, me->photo_id, false))
    {
        me->photo_id = SL_LOG_ID_NONE;
        me->resolved = false;
        (void)QTimeEvt_disarm(&me->camTimeout);
        return;
    }
    me->resolved = true;
    (void)QTimeEvt_disarm(&me->camTimeout);
    QTimeEvt_armX(&me->camTimeout, TICKS_MIN(TBD_CAMLINK_RETRY_MS), 0U);
}

static void photo_resolve(Lock * const me, sl_log_type_t type, uint32_t arg)
{
    me->res_type = (uint8_t)type;
    me->res_arg = arg;
    photo_flush(me);
}

/* K05: запит кадру до AO Camera. Відповідь — CAPTURE_DONE (зайнята — зі статусом REJECTED). false —
 * подію не створено чи не поставлено (пул / черга Camera): як відмова камери в ЛР4 */
static bool camera_request(uint32_t seq)
{
    CaptureReqEvt *r = Q_NEW_X(CaptureReqEvt, LOCK_POST_MARGIN, CAPTURE_REQ_SIG);

    if (r == (CaptureReqEvt *)0)
    {
        return false;
    }
    r->alarm_id = seq;
    return QACTIVE_POST_X(AO_Camera, &r->super, LOCK_POST_MARGIN, (void *)0);
}

/* K05: результату вже не чекаємо (тайм-аут) — камера кидає кадр, щоб не займати Flash дарма */
static void camera_cancel(uint32_t seq)
{
    if (QP_SCN_CAMERA_ONE_STEP != 0)
    {
        Evt_Log("cam_cancel");   /* лише збірка 33 A: пара cam_cancel → cam_stopped */
    }
    CaptureReqEvt *r = Q_NEW_X(CaptureReqEvt, LOCK_POST_MARGIN, CANCEL_SIG);

    if (r != (CaptureReqEvt *)0)
    {
        r->alarm_id = seq;
        (void)QACTIVE_POST_X(AO_Camera, &r->super, LOCK_POST_MARGIN, (void *)0);   /* не дійшло — камера закінчить сама, Lock результат відкине */
    }
}

/* Кадр для записаної тривоги seq. true — камера прийняла запит, кадр у польоті */
static bool photo_request(Lock * const me, uint32_t seq)
{
    if (seq == SL_LOG_ID_NONE)
    {
        s_stats.cam.skipped_no_id++;   /* тривогу не записано — кадр нікуди прив'язати */
        return false;
    }
    if (me->photo_id != SL_LOG_ID_NONE)
    {
        /* камера вже знімає кадр попередньої тривоги: той самий запис і лічильники, що в ЛР4, коли
         * камера відмовила як зайнята. Відхилення від ЛР4: якщо журнал саме цей запис не прийняв,
         * повтору немає (у ЛР4 — до 4 слотів з повтором); можливо лише при повному журналі */
        s_stats.cam.requested++;
        s_stats.cam.rejected++;
        s_stats.cam_rejected++;
        (void)log_rec(me, SL_LOG_PHOTO_ERR, SL_CAM_ERR_REJECTED, seq, false);
        return false;
    }
    s_stats.cam.requested++;
    if (!camera_request(seq))
    {
        s_stats.cam.rejected++;
        s_stats.cam_rejected++;
        (void)log_rec(me, SL_LOG_PHOTO_ERR, SL_CAM_ERR_REJECTED, seq, false);
        return false;
    }
    me->photo_id = seq;
    me->resolved = false;
    me->t_req_ms = Platform_Millis();
    (void)QTimeEvt_disarm(&me->camTimeout);   /* застаріла подія повтору могла лишитися взведеною */
    QTimeEvt_armX(&me->camTimeout, TICKS_MIN(TBD_CAM_RESULT_TIMEOUT_MS), 0U);
    return true;
}

/* CAPTURE_DONE: true — це результат кадру в польоті і його записано (або чекає повтору) */
static bool photo_done(Lock * const me, CaptureDoneEvt const * const d)
{
    if ((me->photo_id == SL_LOG_ID_NONE) || me->resolved || (d->event_id != me->photo_id))
    {
        s_stats.cam.unknown++;   /* дубль, чужий ID або запізнілий після тайм-ауту (9.3.6) */
        return false;
    }
    if (d->status == (uint8_t)SL_CAM_OK)
    {
        s_stats.cam.ok++;
        photo_resolve(me, SL_LOG_PHOTO, d->frame_id);
    }
    else if (d->status == (uint8_t)SL_CAM_ERR_REJECTED)
    {
        /* K05: камера відмовила вже після запиту (зайнята) — ті самі лічильники, що відмова в ЛР4 */
        s_stats.cam.rejected++;
        s_stats.cam_rejected++;
        photo_resolve(me, SL_LOG_PHOTO_ERR, SL_CAM_ERR_REJECTED);
    }
    else
    {
        s_stats.cam.failed++;
        photo_resolve(me, SL_LOG_PHOTO_ERR,
                      (d->status < (uint8_t)SL_CAM_STATUS_COUNT) ? d->status : (uint32_t)SL_CAM_ERR_CAPTURE);
    }
    return true;
}

/* CAM_TIMEOUT: або результату не дочекались, або це повтор запису результату */
static void photo_timeout(Lock * const me)
{
    if (me->photo_id == SL_LOG_ID_NONE)
    {
        return;
    }
    if (me->resolved)
    {
        photo_flush(me);
        return;
    }
    if ((uint32_t)(Platform_Millis() - me->t_req_ms) < TBD_CAM_RESULT_TIMEOUT_MS)
    {
        return;   /* застаріла CAM_TIMEOUT попереднього кадру вже стояла в черзі, коли disarm не встиг */
    }
    s_stats.cam.timeouts++;
    if (QP_SCN_CAM_NO_CANCEL == 0)
    {
        camera_cancel(me->photo_id);
    }
    photo_resolve(me, SL_LOG_PHOTO_ERR, SL_CAM_ERR_TIMEOUT);
}

/* MOTION / TAMPER у LOCKED: запис з replyTo; кадр — коли прийде LOG_ID */
static void alarm_log(Lock * const me, QEvt const * const e)
{
    LockEvt const * const le = Q_EVT_CAST(LockEvt);

    if (e->sig == MOTION_SIG)
    {
        Evt_Log("alarm_triggered");   /* пара pir_trig → alarm_triggered (metrics-spec §3.3) */
    }
    if (!log_rec(me, (e->sig == MOTION_SIG) ? SL_LOG_MOTION : SL_LOG_TAMPER, le->arg, 0U, true))
    {
        s_stats.cam.skipped_no_id++;   /* Storage не прийняла: ID не буде */
    }
}

/* Подія задачі ЛР4 узята в обробку: evq_wait і EVT name=fsm_<подія>, як SmartLock_TakeEvent() у ЛР4.
 * Викликають листові стани: лист отримує подію першим і рівно один раз */
static void evt_taken(QEvt const * const e)
{
    if ((e->sig >= LOCK_REQ_SIG) && (e->sig <= ENV_WARNING_SIG))
    {
        LockEvt const * const le = Q_EVT_CAST(LockEvt);

        SmartLock_EventTaken((sl_event_type_t)le->type, le->t_cycles);
    }
}

/* ---- конструктор і доступ ------------------------------------------------------- */

void Lock_ctor(void)
{
    Lock * const me = &l_lock;

    QActive_ctor(&me->super, Q_STATE_CAST(&Lock_initial));
    QTimeEvt_ctorX(&me->exitTimeout, &me->super, EXIT_TIMEOUT_SIG, 0U);
    QTimeEvt_ctorX(&me->camTimeout, &me->super, CAM_TIMEOUT_SIG, 0U);
    me->door = SL_DOOR_UNKNOWN;
    me->t_start_ms = 0U;
    me->exit_ms = SL_EXIT_DELAY_MS;
    me->tag = 0U;
    me->photo_id = SL_LOG_ID_NONE;
    me->resolved = false;
    s_stats = (lock_stats_t){ 0U };
    me->t_req_ms = 0U;
    s_diag_state = SL_STATE_UNLOCKED;
    s_running = false;
}

const char *Lock_StateName(void)
{
    return SmartLock_FsmStateName(s_diag_state);
}

void Lock_Stats(lock_stats_t *out)
{
    *out = s_stats;
}

/* ---- міст для задач ЛР4 (smartlock_hooks.h): сильні версії --------------------- */

static const QSignal l_sig_of[SL_EV_COUNT] = {
    [SL_EV_NONE] = 0U,
    [SL_EV_LOCK_REQUEST] = LOCK_REQ_SIG,  [SL_EV_MOTION] = MOTION_SIG,
    [SL_EV_TAMPER] = TAMPER_SIG,          [SL_EV_DOOR_OPEN] = DOOR_OPEN_SIG,
    [SL_EV_DOOR_CLOSED] = DOOR_CLOSED_SIG, [SL_EV_CODE_OK] = CODE_OK_SIG,
    [SL_EV_CODE_WRONG] = CODE_WRONG_SIG,  [SL_EV_ENV_WARNING] = ENV_WARNING_SIG,
};

/* SmartLock_PostEvent() задач buttons / security / env ЛР4 (задачний контекст), коли Lock працює.
 * false — немає місця в пулі або черзі Lock: event_queue.c рахує це як EVQ dropped, як у ЛР4 */
bool SmartLock_LockPost(sl_event_type_t type, uint32_t arg, uint32_t t_cycles)
{
    LockEvt *le;

    if (((unsigned)type <= (unsigned)SL_EV_NONE) || ((unsigned)type >= (unsigned)SL_EV_COUNT))
    {
        return false;
    }
    le = Q_NEW_X(LockEvt, LOCK_POST_MARGIN, l_sig_of[type]);
    if (le == (LockEvt *)0)
    {
        return false;
    }
    le->arg = arg;
    le->type = (uint8_t)type;
    le->t_cycles = t_cycles;
    return QACTIVE_POST_X(AO_Lock, &le->super, LOCK_POST_MARGIN, (void *)0);   /* false — подію QP повернула в пул */
}

bool SmartLock_LockRunning(void)
{
    return s_running;
}

/* DIAG name=fsm і name=camlink тими самими рядками, що в ЛР4 (sl_diag.c) */
bool SmartLock_LockDiag(uint8_t *state, uint32_t *ignored, uint32_t *cam_rejected,
                        sl_camlink_stats_t *cam, unsigned *pending)
{
    if (!s_running)
    {
        return false;
    }
    *state = (uint8_t)s_diag_state;
    *ignored = s_stats.ignored;
    *cam_rejected = s_stats.cam_rejected;
    *cam = s_stats.cam;
    *pending = (l_lock.photo_id != SL_LOG_ID_NONE) ? 1U : 0U;   /* лише читання слова */
    return true;
}

/* ---- машина станів -------------------------------------------------------------- */

static QState Lock_initial(Lock * const me, void const * const par)
{
    sl_event_t ev;

    Q_UNUSED_PAR(par);
    Platform_ServoSetPulseUs(TBD_SERVO_UNLOCK_US);   /* UNLOCKED = засувка UNLOCK; без журналу, як у ЛР4 */
    s_running = true;

    /* Події, які задачі ЛР4 встигли покласти в кільце до старту Lock (self-test, App_Init) */
    while (SmartLock_TakeEvent(&ev))
    {
        if (!SmartLock_LockPost(ev.type, ev.arg, ev.t_cycles))
        {
            s_stats.early_dropped++;   /* черга Lock менша за кільце ЛР4 — не втратити мовчки */
        }
    }
    (void)me;
    return Q_TRAN(&Lock_unlocked);
}

/* lock — суперстан усіх станів: стан дверей, ENV_WARNING, кадр, що закінчується поза LOCKED */
static QState Lock_lock(Lock * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case CTX_PING_SIG:
        {
            App_OsCostCtxTaken();   /* K06: OSCOST CTX — у будь-якому стані, стан не змінює */
            return Q_HANDLED();
        }
        case DOOR_OPEN_SIG:
        case DOOR_CLOSED_SIG:
        {
            sl_door_t const door = (e->sig == DOOR_OPEN_SIG) ? SL_DOOR_OPEN : SL_DOOR_CLOSED;

            if (me->door == door)
            {
                s_stats.ignored++;   /* повтор того самого стану геркона */
                return Q_HANDLED();
            }
            me->door = door;
            if (TBD_SL_LOG_DOOR_EVENTS != 0)
            {
                log_simple(me, (door == SL_DOOR_OPEN) ? SL_LOG_DOOR_OPEN : SL_LOG_DOOR_CLOSED,
                           Q_EVT_CAST(LockEvt)->arg);
            }
            return Q_HANDLED();
        }
#if (QP_SCN_LOCK_WORK_MS != 0U)
        case QP_SAMPLE_SIG:     /* лише збірка 33 B: QP_SCN_LOCK_WORK_MS роботи без блокування */
        {
            uint32_t const t0 = Platform_Cycles();
            uint32_t const lim = (Platform_CpuHz() / 1000U) * QP_SCN_LOCK_WORK_MS;

            while ((uint32_t)(Platform_Cycles() - t0) < lim)
            {
            }
            return Q_HANDLED();
        }
#endif
        case ENV_WARNING_SIG:   /* FR-14: у будь-якому стані, засувкою не керує */
        {
            log_simple(me, SL_LOG_ENV_WARNING, Q_EVT_CAST(LockEvt)->arg);
            return Q_HANDLED();
        }
        case LOG_ID_SIG:        /* тривога записана, а LOCKED уже немає (CODE_OK раніше LOG_ID) */
        {
            (void)photo_request(me, Q_EVT_CAST(LogIdEvt)->seq);
            return Q_HANDLED();
        }
        case CAPTURE_DONE_SIG:
        {
            (void)photo_done(me, Q_EVT_CAST(CaptureDoneEvt));
            return Q_HANDLED();
        }
        case CAM_TIMEOUT_SIG:
        {
            photo_timeout(me);
            return Q_HANDLED();
        }
        case LOCK_REQ_SIG:
        case MOTION_SIG:
        case TAMPER_SIG:
        case CODE_OK_SIG:
        case CODE_WRONG_SIG:
        {
            s_stats.ignored++;   /* у цьому стані подія не має сенсу (FR-02, FR-05, FR-10, FR-11) */
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&QHsm_top);
}

static QState Lock_unlocked(Lock * const me, QEvt const * const e)
{
    evt_taken(e);
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            s_diag_state = SL_STATE_UNLOCKED;
            return Q_HANDLED();
        }
        case LOCK_REQ_SIG:
        {
            uint32_t const now = Platform_Millis();
            uint32_t const stamp = Q_EVT_CAST(LockEvt)->arg;
            uint32_t const age = now - stamp;

            /* Відлік від прийнятого B1, якщо мітка не з майбутнього і не старша за відлік */
            me->t_start_ms = now;
            me->exit_ms = SL_EXIT_DELAY_MS;
            if ((stamp != SL_LOCK_REQ_T_NOW) && (age < SL_EXIT_DELAY_MS))
            {
                me->t_start_ms = stamp;
                me->exit_ms = SL_EXIT_DELAY_MS - age;
            }
            log_simple(me, SL_LOG_LOCK_ACTIVATED, SL_EXIT_DELAY_MS);
            return Q_TRAN(&Lock_exit_delay);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_lock);
}

/* locking — EXIT_DELAY (FR-01): засувка відчинена, повторний B1 не перезапускає відлік */
static QState Lock_locking(Lock * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            s_diag_state = SL_STATE_EXIT_DELAY;
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    (void)me;
    return Q_SUPER(&Lock_lock);
}

static QState Lock_exit_delay(Lock * const me, QEvt const * const e)
{
    evt_taken(e);
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            QTimeEvt_armX(&me->exitTimeout, TICKS_MIN(me->exit_ms), 0U);
            return Q_HANDLED();
        }
        case Q_EXIT_SIG:
        {
            (void)QTimeEvt_disarm(&me->exitTimeout);
            return Q_HANDLED();
        }
        case EXIT_TIMEOUT_SIG:
        {
            if (me->door == SL_DOOR_CLOSED)
            {
                return Q_TRAN(&Lock_locked);
            }
            return Q_TRAN(&Lock_waiting_door);   /* відчинені або невідомо: засувка лишається UNLOCK */
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_locking);
}

/* Відлік завершено, двері відчинені: LOCKED — лише після DOOR_CLOSED, без нового відліку (FR-13) */
static QState Lock_waiting_door(Lock * const me, QEvt const * const e)
{
    evt_taken(e);
    switch (e->sig)
    {
        case DOOR_CLOSED_SIG:
        {
            if (me->door == SL_DOOR_CLOSED)
            {
                break;   /* повтор — як у суперстані */
            }
            me->door = SL_DOOR_CLOSED;
            if (TBD_SL_LOG_DOOR_EVENTS != 0)
            {
                log_simple(me, SL_LOG_DOOR_CLOSED, Q_EVT_CAST(LockEvt)->arg);
            }
            return Q_TRAN(&Lock_locked);
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_locking);
}

/* locked — LOCKED: засувка замкнена; CODE_OK — один раз тут для armed і alarm */
static QState Lock_locked(Lock * const me, QEvt const * const e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
        {
            s_diag_state = SL_STATE_LOCKED;
            servo_move(me, TBD_SERVO_LOCK_US);
            log_simple(me, SL_LOG_LOCKED, Platform_Millis() - me->t_start_ms);
            return Q_HANDLED();
        }
        case Q_INIT_SIG:
        {
            return Q_TRAN(&Lock_armed);
        }
        case CODE_OK_SIG:
        {
            servo_move(me, TBD_SERVO_UNLOCK_US);
            log_simple(me, SL_LOG_ACCESS_GRANTED, Q_EVT_CAST(LockEvt)->arg);
            log_simple(me, SL_LOG_UNLOCKED, 0U);
            return Q_TRAN(&Lock_unlocked);   /* автоблокування немає (FR-11) */
        }
        case CODE_WRONG_SIG:
        {
            log_simple(me, SL_LOG_WRONG_CODE, Q_EVT_CAST(LockEvt)->arg);
            return Q_HANDLED();
        }
        case DOOR_OPEN_SIG:
        {
            if (me->door == SL_DOOR_OPEN)
            {
                break;   /* повтор — як у суперстані */
            }
            me->door = SL_DOOR_OPEN;
            log_simple(me, SL_LOG_FORCED_OPEN, 0U);   /* стан лишається LOCKED, без кадру (FR-13) */
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_lock);
}

static QState Lock_armed(Lock * const me, QEvt const * const e)
{
    evt_taken(e);
    switch (e->sig)
    {
        case MOTION_SIG:
        case TAMPER_SIG:
        {
            alarm_log(me, e);   /* кадр — коли Storage відповість LOG_ID */
            return Q_HANDLED();
        }
        case LOG_ID_SIG:
        {
            if (photo_request(me, Q_EVT_CAST(LogIdEvt)->seq))
            {
                return Q_TRAN(&Lock_alarm);
            }
            return Q_HANDLED();
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_locked);
}

/* alarm — кадр тривоги знімається; нова тривога пишеться, але кадру не отримує (камера одна) */
static QState Lock_alarm(Lock * const me, QEvt const * const e)
{
    evt_taken(e);
    switch (e->sig)
    {
        case MOTION_SIG:
        case TAMPER_SIG:
        {
            alarm_log(me, e);   /* LOG_ID → PHOTO_ERR REJECTED у photo_request() */
            return Q_HANDLED();
        }
        case CAPTURE_DONE_SIG:
        {
            if (photo_done(me, Q_EVT_CAST(CaptureDoneEvt)) && !me->resolved)
            {
                return Q_TRAN(&Lock_armed);
            }
            return Q_HANDLED();
        }
        case CAM_TIMEOUT_SIG:
        {
            photo_timeout(me);
            if (me->photo_id == SL_LOG_ID_NONE)
            {
                return Q_TRAN(&Lock_armed);
            }
            return Q_HANDLED();   /* результат чекає повтору запису */
        }
        default:
        {
            break;
        }
    }
    return Q_SUPER(&Lock_locked);
}
