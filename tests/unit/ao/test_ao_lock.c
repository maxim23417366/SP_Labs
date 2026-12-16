/**
  * @file    test_ao_lock.c
  * @brief   ЛР5 (K03): AO Lock на справжньому QP/C (порт tests/qp_host): FR-01…FR-04,
  *          FR-11, FR-13, кадр тривоги, ті самі записи журналу, що в ЛР4 (test_sl_fsm.c).
  *
  *          Storage тут — дубль: Storage_post() записує запис і, якщо є replyTo, одразу
  *          відповідає LOG_ID з наступним номером. Камера — слабка заглушка sl_camera_link.c
  *          (SmartLock_CameraStubSetAccept), її результат — SmartLock_OnCameraResult(), як
  *          у задачі camera ЛР4.
  */
#include <string.h>
#include "unity.h"
#include "ao_events.h"
#include "ao_host.h"
#include "ao_lock.h"
#include "ao_storage.h"
#include "event_queue.h"
#include "fake_platform.h"
#include "sl_camera_link.h"
#include "sl_fsm.h"
#include "sl_journal.h"

/* ---- дубль Storage ------------------------------------------------------------- */

#define LOG_MAX 64U

static sl_log_rec_t s_log[LOG_MAX];
static unsigned     s_n;
static uint32_t     s_next_seq;
static unsigned     s_refuse;     /* скільки наступних Storage_post відмовити */
static bool         s_no_id;      /* LOG_ID з SL_LOG_ID_NONE */

bool Storage_post(QActive *replyTo, uint16_t tag, const sl_log_rec_t *rec)
{
    uint32_t seq;

    if (s_refuse > 0U)
    {
        s_refuse--;
        return false;
    }
    seq = s_no_id ? SL_LOG_ID_NONE : s_next_seq++;
    TEST_ASSERT_LESS_THAN_UINT(LOG_MAX, s_n);
    s_log[s_n] = *rec;
    s_log[s_n].seq = seq;
    s_n++;
    if (replyTo != (QActive *)0)
    {
        LogIdEvt *d = Q_NEW(LogIdEvt, LOG_ID_SIG);

        d->tag = tag;
        d->seq = seq;
        QACTIVE_POST(replyTo, &d->super, NULL);
    }
    return true;
}

/* ---- допоміжне ------------------------------------------------------------------ */

static void post(sl_event_type_t type, uint32_t arg)
{
    TEST_ASSERT_TRUE(SmartLock_PostEvent(type, arg));   /* шлях задач ЛР4 — через міст */
    (void)ao_host_run();
}

static void wait_ms(uint32_t ms)
{
    ao_host_ms(ms);
}

static unsigned count(sl_log_type_t type)
{
    unsigned n = 0U;

    for (unsigned i = 0U; i < s_n; i++)
    {
        n += (s_log[i].type == (uint8_t)type) ? 1U : 0U;
    }
    return n;
}

static const sl_log_rec_t *last(sl_log_type_t type)
{
    for (unsigned i = s_n; i > 0U; i--)
    {
        if (s_log[i - 1U].type == (uint8_t)type)
        {
            return &s_log[i - 1U];
        }
    }
    TEST_FAIL_MESSAGE("запису такого типу немає");
    return NULL;
}

static uint8_t state(void)
{
    uint8_t st;
    uint32_t ig;
    uint32_t cr;
    sl_camlink_stats_t cam;
    unsigned pending;

    TEST_ASSERT_TRUE(SmartLock_LockDiag(&st, &ig, &cr, &cam, &pending));
    return st;
}

static lock_stats_t stats(void)
{
    lock_stats_t s;

    Lock_Stats(&s);
    return s;
}

/* Часова подія спрацьовує не раніше заданого: відлік — 15 000 мс + 1 тік (ao_lock.c, TICKS_MIN) */
#define EXIT_DONE_MS  (SL_EXIT_DELAY_MS + 1U)

/* Від UNLOCKED до LOCKED: двері зачинені, B1, 15 с */
static void to_locked(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);
    wait_ms(EXIT_DONE_MS);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
}

void setUp(void)
{
    fake_platform_reset();
    fake_platform.now_ms = 1000U;
    memset(s_log, 0, sizeof(s_log));
    s_n = 0U;
    s_next_seq = 1U;
    s_refuse = 0U;
    s_no_id = false;
    SmartLock_CameraStubReset();
    SmartLock_EventsInit();
    ao_host_reset(32U, 4U);
    Lock_ctor();
    ao_host_start(AO_Lock, AO_PRIO_LOCK, 12U);
    (void)ao_host_run();
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
}

/* ---- старт і FR-01…FR-04 -------------------------------------------------------- */

static void test_starts_unlocked_servo_unlock_without_journal(void)
{
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_UNLOCKED, state());
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_UNLOCK_US, fake_platform.servo_pulse_us);
    TEST_ASSERT_EQUAL_UINT(0U, s_n);
    TEST_ASSERT_TRUE(SmartLock_LockRunning());
}

static void test_events_posted_before_start_are_not_lost(void)
{
    /* задачі ЛР4 поклали подію в кільце до старту Lock (міст ще не працював) */
    ao_host_reset(32U, 4U);
    Lock_ctor();
    TEST_ASSERT_FALSE(SmartLock_LockRunning());
    TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_DOOR_CLOSED, 0U));
    ao_host_start(AO_Lock, AO_PRIO_LOCK, 12U);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_DOOR_CLOSED));
}

static void test_b1_starts_15_s_and_locks_closed_door(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_EXIT_DELAY, state());
    TEST_ASSERT_EQUAL_UINT32(SL_EXIT_DELAY_MS, last(SL_LOG_LOCK_ACTIVATED)->arg);
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_UNLOCK_US, fake_platform.servo_pulse_us);

    wait_ms(SL_EXIT_DELAY_MS);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_EXIT_DELAY, state());   /* FR-03: не раніше 15 с */
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_LOCKED));

    wait_ms(1U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_LOCK_US, fake_platform.servo_pulse_us);
    TEST_ASSERT_UINT32_WITHIN(1U, SL_EXIT_DELAY_MS, last(SL_LOG_LOCKED)->arg);   /* 15,0 ± 0,1 с */
}

static void test_repeated_b1_does_not_restart_countdown(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);
    wait_ms(10000U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);   /* E2E-01 */
    wait_ms(5001U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_LOCK_ACTIVATED));
    TEST_ASSERT_EQUAL_UINT32(1U, stats().ignored);
}

static void test_countdown_starts_from_b1_stamp(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, fake_platform.now_ms - 3000U);   /* B1 прийнято 3 с тому */
    wait_ms(EXIT_DONE_MS - 3000U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_UINT32_WITHIN(1U, SL_EXIT_DELAY_MS, last(SL_LOG_LOCKED)->arg);
}

static void test_stale_stamp_is_replaced_by_now(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, fake_platform.now_ms - SL_EXIT_DELAY_MS);   /* старша за відлік */
    wait_ms(SL_EXIT_DELAY_MS);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_EXIT_DELAY, state());
    wait_ms(1U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
}

/* FR-04, FR-13: відчинені двері — засувка не замикається, після DOOR_CLOSED — без нового відліку */
static void test_open_door_waits_then_locks_on_close_without_new_countdown(void)
{
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);   /* двері невідомі = відчинені */
    wait_ms(SL_EXIT_DELAY_MS + 5000U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_EXIT_DELAY, state());
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_UNLOCK_US, fake_platform.servo_pulse_us);

    post(SL_EV_DOOR_CLOSED, 7U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_LOCK_US, fake_platform.servo_pulse_us);
    /* порядок як у ЛР4: DOOR_CLOSED, потім LOCKED */
    TEST_ASSERT_EQUAL_UINT8(SL_LOG_DOOR_CLOSED, s_log[s_n - 2U].type);
    TEST_ASSERT_EQUAL_UINT8(SL_LOG_LOCKED, s_log[s_n - 1U].type);
}

static void test_door_opened_during_countdown_keeps_unlock(void)
{
    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);
    wait_ms(5000U);
    post(SL_EV_DOOR_OPEN, 0U);
    wait_ms(SL_EXIT_DELAY_MS);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_EXIT_DELAY, state());
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_LOCKED));
}

/* ---- LOCKED: код, геркон, FR-10, FR-11, FR-13 ----------------------------------- */

static void test_code_ok_unlocks_and_no_auto_lock(void)
{
    to_locked();
    post(SL_EV_CODE_OK, 1234U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_UNLOCKED, state());
    TEST_ASSERT_EQUAL_UINT32(TBD_SERVO_UNLOCK_US, fake_platform.servo_pulse_us);
    TEST_ASSERT_EQUAL_UINT8(SL_LOG_ACCESS_GRANTED, s_log[s_n - 2U].type);
    TEST_ASSERT_EQUAL_UINT32(1234U, s_log[s_n - 2U].arg);
    TEST_ASSERT_EQUAL_UINT8(SL_LOG_UNLOCKED, s_log[s_n - 1U].type);

    wait_ms(60000U);   /* FR-11 */
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_UNLOCKED, state());
}

static void test_wrong_code_logged_stays_locked(void)
{
    to_locked();
    post(SL_EV_CODE_WRONG, 77U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_EQUAL_UINT32(77U, last(SL_LOG_WRONG_CODE)->arg);
}

static void test_codes_and_alarms_ignored_outside_locked(void)
{
    post(SL_EV_CODE_OK, 1U);
    post(SL_EV_CODE_WRONG, 1U);
    post(SL_EV_MOTION, 1U);
    post(SL_EV_TAMPER, 1U);
    TEST_ASSERT_EQUAL_UINT(0U, s_n);
    TEST_ASSERT_EQUAL_UINT32(4U, stats().ignored);
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraStubCalls());
}

static void test_forced_open_in_locked_without_photo(void)
{
    to_locked();
    post(SL_EV_DOOR_OPEN, 0U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_FORCED_OPEN));
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_DOOR_OPEN));
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraStubCalls());

    post(SL_EV_DOOR_OPEN, 0U);   /* повтор того самого стану */
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_FORCED_OPEN));
}

static void test_env_warning_logged_in_any_state(void)
{
    post(SL_EV_ENV_WARNING, 41U);
    to_locked();
    post(SL_EV_ENV_WARNING, 42U);
    TEST_ASSERT_EQUAL_UINT(2U, count(SL_LOG_ENV_WARNING));
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, state());
}

/* ---- тривога і кадр (FR-05…FR-07) ----------------------------------------------- */

static void test_motion_logs_and_requests_one_frame_then_photo(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 5U);
    {
        uint32_t id = last(SL_LOG_MOTION)->seq;

        TEST_ASSERT_EQUAL_UINT(1U, SmartLock_CameraStubCalls());
        TEST_ASSERT_EQUAL_UINT32(id, SmartLock_CameraStubLastId());

        SmartLock_OnCameraResult(id, 9U, SL_CAM_OK);   /* задача camera ЛР4 */
        (void)ao_host_run();
        TEST_ASSERT_EQUAL_UINT32(9U, last(SL_LOG_PHOTO)->arg);
        TEST_ASSERT_EQUAL_UINT32(id, last(SL_LOG_PHOTO)->ref);
    }
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam.ok);
}

static void test_tamper_also_takes_photo(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_TAMPER, 3U);
    TEST_ASSERT_EQUAL_UINT32(last(SL_LOG_TAMPER)->seq, SmartLock_CameraStubLastId());
}

static void test_camera_rejects_photo_err_rejected(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(false);
    post(SL_EV_MOTION, 1U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_REJECTED, last(SL_LOG_PHOTO_ERR)->arg);
    TEST_ASSERT_EQUAL_UINT32(last(SL_LOG_MOTION)->seq, last(SL_LOG_PHOTO_ERR)->ref);
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam_rejected);
}

static void test_second_alarm_while_frame_in_flight_gets_photo_err(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    post(SL_EV_TAMPER, 2U);
    TEST_ASSERT_EQUAL_UINT(1U, SmartLock_CameraStubCalls());   /* камера одна: запит не дублюється */
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_TAMPER));
    TEST_ASSERT_EQUAL_UINT32(last(SL_LOG_TAMPER)->seq, last(SL_LOG_PHOTO_ERR)->ref);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_REJECTED, last(SL_LOG_PHOTO_ERR)->arg);
    TEST_ASSERT_EQUAL_UINT32(2U, stats().cam.requested);   /* лічильники як у ЛР4 */
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam_rejected);
}

static void test_photo_timeout_then_late_result_ignored(void)
{
    uint32_t id;

    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    id = last(SL_LOG_MOTION)->seq;
    wait_ms(TBD_CAM_RESULT_TIMEOUT_MS);
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_PHOTO_ERR));
    wait_ms(1U);
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_TIMEOUT, last(SL_LOG_PHOTO_ERR)->arg);

    SmartLock_OnCameraResult(id, 4U, SL_CAM_OK);   /* запізнілий (сценарій 9.3.6) */
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_PHOTO));
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam.unknown);

    /* після тайм-ауту нова тривога знову отримує кадр */
    post(SL_EV_MOTION, 2U);
    TEST_ASSERT_EQUAL_UINT(2U, SmartLock_CameraStubCalls());
}

static void test_camera_failure_photo_err_with_status(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    SmartLock_OnCameraResult(SmartLock_CameraStubLastId(), 0U, SL_CAM_ERR_STORE);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT32(SL_CAM_ERR_STORE, last(SL_LOG_PHOTO_ERR)->arg);
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam.failed);
}

static void test_no_log_id_no_photo(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    s_no_id = true;   /* Storage: черга відкладених повна */
    post(SL_EV_MOTION, 1U);
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraStubCalls());
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam.skipped_no_id);
}

static void test_storage_refuses_alarm_no_photo(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    s_refuse = 1U;
    post(SL_EV_MOTION, 1U);
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraStubCalls());
    TEST_ASSERT_EQUAL_UINT32(1U, stats().cam.skipped_no_id);
}

/* Кадр, запитаний у LOCKED, дописується в журнал і після CODE_OK (як у ЛР4) */
static void test_photo_logged_after_unlock(void)
{
    uint32_t id;

    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    id = last(SL_LOG_MOTION)->seq;
    post(SL_EV_CODE_OK, 1U);
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_UNLOCKED, state());
    SmartLock_OnCameraResult(id, 6U, SL_CAM_OK);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT32(id, last(SL_LOG_PHOTO)->ref);
}

/* Рівно один PHOTO на тривогу: Storage не прийняла запис результату — повтор */
static void test_photo_record_retried_when_storage_refuses(void)
{
    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    s_refuse = 1U;
    SmartLock_OnCameraResult(SmartLock_CameraStubLastId(), 8U, SL_CAM_OK);
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_PHOTO));
    wait_ms(TBD_CAMLINK_RETRY_MS + 1U);
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_PHOTO));
    wait_ms(TBD_CAM_RESULT_TIMEOUT_MS);
    TEST_ASSERT_EQUAL_UINT(1U, count(SL_LOG_PHOTO));
    TEST_ASSERT_EQUAL_UINT(0U, count(SL_LOG_PHOTO_ERR));

    post(SL_EV_MOTION, 2U);   /* alarm закрито: новий кадр */
    TEST_ASSERT_EQUAL_UINT(2U, SmartLock_CameraStubCalls());
}

/* Камера ЛР4 питає перед записом кадру у Flash: чужий і запізнілий кадр не пишеться (9.3.6) */
static void test_awaiting_only_for_frame_in_flight(void)
{
    uint32_t id;

    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    id = SmartLock_CameraStubLastId();
    TEST_ASSERT_TRUE(SmartLock_CameraLinkAwaiting(id));
    TEST_ASSERT_FALSE(SmartLock_CameraLinkAwaiting(id + 1U));
    wait_ms(TBD_CAM_RESULT_TIMEOUT_MS + 1U);
    TEST_ASSERT_FALSE(SmartLock_CameraLinkAwaiting(id));
}

/* Ті самі виміри, що в ЛР4: STAT evq_wait і EVT name=fsm_<подія> при обробці */
static void test_taken_event_measured_like_lr4(void)
{
    uint32_t before = SmartLock_EventsWaitStat()->count;

    post(SL_EV_DOOR_CLOSED, 0U);
    post(SL_EV_LOCK_REQUEST, SL_LOCK_REQ_T_NOW);
    TEST_ASSERT_EQUAL_UINT32(before + 2U, SmartLock_EventsWaitStat()->count);
}

/* ---- міст і DIAG --------------------------------------------------------------- */

static void test_diag_matches_lock(void)
{
    uint8_t st;
    uint32_t ig;
    uint32_t cr;
    sl_camlink_stats_t cam;
    unsigned pending;

    to_locked();
    SmartLock_CameraStubSetAccept(true);
    post(SL_EV_MOTION, 1U);
    TEST_ASSERT_TRUE(SmartLock_LockDiag(&st, &ig, &cr, &cam, &pending));
    TEST_ASSERT_EQUAL_UINT8(SL_STATE_LOCKED, st);
    TEST_ASSERT_EQUAL_UINT(1U, pending);
    TEST_ASSERT_EQUAL_UINT32(1U, cam.requested);
    TEST_ASSERT_EQUAL_STRING("LOCKED", Lock_StateName());
}

static void test_bridge_drops_when_queue_full(void)
{
    uint32_t before = SmartLock_EventsDropped();
    unsigned ok = 0U;

    /* Lock не виконується — черга 12 з запасом 2 заповнюється */
    for (unsigned i = 0U; i < 20U; i++)
    {
        ok += SmartLock_PostEvent(SL_EV_ENV_WARNING, i) ? 1U : 0U;
    }
    TEST_ASSERT_TRUE(ok < 20U);                                   /* частина відкинута… */
    TEST_ASSERT_EQUAL_UINT32(before + (20U - ok), SmartLock_EventsDropped());   /* …і порахована */
    (void)ao_host_run();
    TEST_ASSERT_EQUAL_UINT(ok, count(SL_LOG_ENV_WARNING));        /* прийняті — оброблено всі */
    post(SL_EV_ENV_WARNING, 99U);                                 /* запас лишився для LOG_ID / часових */
    TEST_ASSERT_EQUAL_UINT(ok + 1U, count(SL_LOG_ENV_WARNING));
}

static void test_camera_result_leaves_pool_reserve(void)
{
    QEvt    *held[32];
    unsigned n = 0U;

    /* Малий пул (32) майже вичерпано: лишилось 2 блоки — запас для Q_NEW без запасу (LOG_ID) */
    while (QF_getPoolFree(1U) > 2U)
    {
        held[n++] = Q_NEW(QEvt, LOCK_REQ_SIG);
    }
    TEST_ASSERT_FALSE(SmartLock_LockCameraResult(5U, 7U, SL_CAM_OK));   /* результат — старим шляхом */
    TEST_ASSERT_EQUAL_UINT(2U, QF_getPoolFree(1U));                     /* останні блоки не взято */
    while (n > 0U)
    {
        QF_gc(held[--n]);
    }
    TEST_ASSERT_TRUE(SmartLock_LockCameraResult(5U, 7U, SL_CAM_OK));    /* є місце — подією */
    (void)ao_host_run();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_starts_unlocked_servo_unlock_without_journal);
    RUN_TEST(test_events_posted_before_start_are_not_lost);
    RUN_TEST(test_b1_starts_15_s_and_locks_closed_door);
    RUN_TEST(test_repeated_b1_does_not_restart_countdown);
    RUN_TEST(test_countdown_starts_from_b1_stamp);
    RUN_TEST(test_stale_stamp_is_replaced_by_now);
    RUN_TEST(test_open_door_waits_then_locks_on_close_without_new_countdown);
    RUN_TEST(test_door_opened_during_countdown_keeps_unlock);
    RUN_TEST(test_code_ok_unlocks_and_no_auto_lock);
    RUN_TEST(test_wrong_code_logged_stays_locked);
    RUN_TEST(test_codes_and_alarms_ignored_outside_locked);
    RUN_TEST(test_forced_open_in_locked_without_photo);
    RUN_TEST(test_env_warning_logged_in_any_state);
    RUN_TEST(test_motion_logs_and_requests_one_frame_then_photo);
    RUN_TEST(test_tamper_also_takes_photo);
    RUN_TEST(test_camera_rejects_photo_err_rejected);
    RUN_TEST(test_second_alarm_while_frame_in_flight_gets_photo_err);
    RUN_TEST(test_photo_timeout_then_late_result_ignored);
    RUN_TEST(test_camera_failure_photo_err_with_status);
    RUN_TEST(test_no_log_id_no_photo);
    RUN_TEST(test_storage_refuses_alarm_no_photo);
    RUN_TEST(test_photo_logged_after_unlock);
    RUN_TEST(test_photo_record_retried_when_storage_refuses);
    RUN_TEST(test_awaiting_only_for_frame_in_flight);
    RUN_TEST(test_taken_event_measured_like_lr4);
    RUN_TEST(test_diag_matches_lock);
    RUN_TEST(test_bridge_drops_when_queue_full);
    RUN_TEST(test_camera_result_leaves_pool_reserve);
    return UNITY_END();
}
