/**
  * @file    test_os_seam.c
  * @brief   ЛР4 (K03): виклики шва App ↔ ОС (App/app_os.h) з боку модулів App —
  *          з рахівником fake_app_os: секції парні й не глибші за 2, пробудження
  *          йдуть лише після прийнятого запису в чергу / кільце / журнал, а
  *          відхилений запис нікого не будить.
  *          Бекенд журналу — мок: власна SmartLock_JournalOps() (без storage_ops.c).
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "app_os.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_app_os.h"
#include "fake_platform.h"
#include "perf.h"
#include "sched.h"
#include "sl_camera_link.h"
#include "sl_journal.h"
#include "smartlock_hooks.h"
#include "stats.h"
#include "storage.h"

static unsigned mock_appends;

static dev_status_t mock_append(const sl_log_rec_t *rec)
{
  (void)rec;
  mock_appends++;
  return DEV_OK;
}

const sl_journal_ops_t *SmartLock_JournalOps(void)
{
  static const sl_journal_ops_t ops = { mock_append };

  return &ops;
}

void setUp(void)
{
  fake_platform_reset();
  fake_app_os_reset();
  mock_appends = 0U;
  Evt_Init();
  SmartLock_EventsInit();
  SmartLock_JournalInit();
  SmartLock_CameraLinkInit();
  SmartLock_CameraStubSetAccept(true);
  fake_app_os_reset();
}

void tearDown(void)
{
}

static void assert_sections_balanced(void)
{
  TEST_ASSERT_EQUAL_UINT(fake_app_os.enters, fake_app_os.exits);
  TEST_ASSERT_EQUAL_INT(0, fake_app_os.depth);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.underflows);
  TEST_ASSERT_TRUE(fake_app_os.max_depth <= 2);   /* секції короткі й майже не вкладаються */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes_bad);
}

/* ---- черга подій → fsm ---------------------------------------------------------- */
static void test_post_event_wakes_fsm_only_when_accepted(void)
{
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_NONE, 0U));
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_COUNT, 0U));
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_FSM]);

  for (unsigned i = 0U; i < TBD_EVQ_LEN; i++)
  {
    TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_MOTION, i));
  }
  TEST_ASSERT_EQUAL_UINT(TBD_EVQ_LEN, fake_app_os.wakes[APP_TASK_FSM]);
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_MOTION, 99U));   /* черга повна */
  TEST_ASSERT_EQUAL_UINT(TBD_EVQ_LEN, fake_app_os.wakes[APP_TASK_FSM]);
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_EventsDropped());
  assert_sections_balanced();
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_STORAGE]);
}

static void test_take_event_is_sectioned_and_logs_for_logger(void)
{
  sl_event_t ev;

  TEST_ASSERT_FALSE(SmartLock_TakeEvent(&ev));   /* порожня */
  TEST_ASSERT_FALSE(SmartLock_TakeEvent(NULL));
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_LOGGER]);

  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_TAMPER, 1U));
  TEST_ASSERT_TRUE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_EQUAL(SL_EV_TAMPER, ev.type);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.wakes[APP_TASK_LOGGER]);   /* EVT fsm_tamper */
  SmartLock_EventsResetStats();
  assert_sections_balanced();
}

/* ---- кільце EVT → logger -------------------------------------------------------- */
static void test_evt_log_wakes_logger_and_drop_does_not(void)
{
  for (unsigned i = 0U; i < EVT_RING_LEN; i++)
  {
    Evt_Log("x");
  }
  TEST_ASSERT_EQUAL_UINT(EVT_RING_LEN, fake_app_os.wakes[APP_TASK_LOGGER]);
  Evt_Log("overflow");
  TEST_ASSERT_EQUAL_UINT(EVT_RING_LEN, fake_app_os.wakes[APP_TASK_LOGGER]);
  TEST_ASSERT_EQUAL_UINT32(1U, Evt_Dropped());
  assert_sections_balanced();
}

static void test_evt_flush_takes_record_in_section_and_prints_outside(void)
{
  Evt_Log("a");
  Evt_Log("b");
  Evt_Log("c");
  fake_app_os.enters = 0U;
  fake_app_os.exits = 0U;

  fflush(stdout);
  {
    FILE *tmp = tmpfile();
    int   saved = dup(1);

    dup2(fileno(tmp), 1);
    TEST_ASSERT_EQUAL_UINT(2U, Evt_Flush(2U));
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    fclose(tmp);
  }
  TEST_ASSERT_EQUAL_UINT(1U, Evt_Pending());
  /* дві порції = дві секції; порожнє кільце й ліміт — без зайвих секцій */
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.enters);
  assert_sections_balanced();
}

/* ---- журнал → storage ----------------------------------------------------------- */
static void test_log_event_wakes_storage_per_accepted_record(void)
{
  uint32_t id;

  TEST_ASSERT_EQUAL_UINT32(SL_LOG_ID_NONE, SmartLock_LogEvent(SL_LOG_NONE, 0U));   /* не тип */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_STORAGE]);

  id = SmartLock_LogEvent(SL_LOG_LOCKED, 1U);
  TEST_ASSERT_NOT_EQUAL(SL_LOG_ID_NONE, id);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.wakes[APP_TASK_STORAGE]);
  TEST_ASSERT_EQUAL_UINT32(id + 1U, SmartLock_LogEventRef(SL_LOG_MOTION, 0U, id));
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.wakes[APP_TASK_STORAGE]);
  assert_sections_balanced();
}

static void test_log_event_full_fifo_drops_without_wake(void)
{
  unsigned wakes;

  /* звичайні записи заповнюють FIFO до резерву; далі — відмова без пробудження */
  for (unsigned i = 0U; i < TBD_JOURNAL_FIFO_LEN; i++)
  {
    (void)SmartLock_LogEvent(SL_LOG_MOTION, i);
  }
  wakes = fake_app_os.wakes[APP_TASK_STORAGE];
  TEST_ASSERT_EQUAL_UINT(TBD_JOURNAL_FIFO_LEN - TBD_JOURNAL_FIFO_RESERVE, wakes);
  TEST_ASSERT_TRUE(SmartLock_JournalDropped() > 0U);
  TEST_ASSERT_EQUAL_UINT32(SL_LOG_ID_NONE, SmartLock_LogEvent(SL_LOG_MOTION, 0U));
  TEST_ASSERT_EQUAL_UINT(wakes, fake_app_os.wakes[APP_TASK_STORAGE]);
  assert_sections_balanced();
}

static void test_storage_poll_and_peek_are_sectioned(void)
{
  sl_log_rec_t rec;
  FILE *tmp = tmpfile();
  int   saved;

  TEST_ASSERT_FALSE(SmartLock_StoragePoll(0U));   /* порожня FIFO */
  TEST_ASSERT_FALSE(SmartLock_JournalPeek(0U, &rec));
  TEST_ASSERT_FALSE(SmartLock_JournalPeek(0U, NULL));
  (void)SmartLock_LogEvent(SL_LOG_UNLOCKED, 3U);
  TEST_ASSERT_TRUE(SmartLock_JournalPeek(0U, &rec));
  TEST_ASSERT_EQUAL_UINT32(3U, rec.arg);

  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  TEST_ASSERT_TRUE(SmartLock_StoragePoll(0U));
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  fclose(tmp);
  TEST_ASSERT_EQUAL_UINT(1U, mock_appends);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_JournalPending());
  assert_sections_balanced();
}

/* ---- час, камера, sched --------------------------------------------------------- */
static void test_perf_time_and_stamp_are_sectioned(void)
{
  fake_platform.now_ms = 5U;
  TEST_ASSERT_EQUAL_UINT64(5000ULL, Perf_TimeUs64());
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.enters);
  (void)Perf_CyclesStampToUs64(1000U);
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.enters);
  assert_sections_balanced();
}

static void test_camera_result_updates_slot_in_one_section(void)
{
  uint32_t id = SmartLock_LogEvent(SL_LOG_MOTION, 0U);

  TEST_ASSERT_TRUE(SmartLock_CameraLinkStart(id, 0U));
  fake_app_os_reset();
  SmartLock_OnCameraResult(id, 42U, SL_CAM_OK);
  TEST_ASSERT_TRUE(fake_app_os.enters >= 1U);
  TEST_ASSERT_TRUE(fake_app_os.wakes[APP_TASK_STORAGE] >= 1U);   /* PHOTO у журнал */
  assert_sections_balanced();

  fake_app_os_reset();
  SmartLock_OnCameraResult(id, 42U, SL_CAM_OK);   /* дубль: слот уже звільнено */
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.enters);
  assert_sections_balanced();
}

static void test_sched_run_task_sections_are_balanced(void)
{
  AppTasks_Init();
  fake_app_os_reset();
  (void)AppTasks_StoragePass();
  TEST_ASSERT_TRUE(fake_app_os.enters >= 1U);
  assert_sections_balanced();
  Sched_ResetStats();
  assert_sections_balanced();
}

/* ---- C4: STATS копіює лічильники під секціями, скидання — теж ------------------------------ */

static char stats_out[16384];

static void print_stats(void)
{
  FILE *tmp = tmpfile();
  int   saved;
  size_t n;

  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  Stats_Print(false);
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(stats_out, 1U, sizeof(stats_out) - 1U, tmp);
  stats_out[n] = '\0';
  fclose(tmp);
}

static void test_stats_print_copies_every_counter_under_a_section(void)
{
  AppTasks_Init();
  fake_app_os_reset();
  print_stats();
  TEST_ASSERT_NOT_NULL(strstr(stats_out, "STATS_BEGIN "));
  TEST_ASSERT_NOT_NULL(strstr(stats_out, "STATS_END"));
  /* цикл, CPU, кожна задача, кожна затримка, камера (2), очікування черги — по секції на копію */
  TEST_ASSERT_TRUE(fake_app_os.enters >= (unsigned)(2 + Sched_Count() + AppTasks_LatencyCount() + 3));
  assert_sections_balanced();
}

static void test_stats_reset_and_stat_add_are_sectioned_per_entry(void)
{
  perf_stat_t st = PERF_STAT_INIT("x");

  AppTasks_Init();
  fake_app_os_reset();
  Stats_Reset();
  /* кожен запис таблиці скидається окремою секцією, а не однією на всю таблицю */
  TEST_ASSERT_TRUE(fake_app_os.enters >= (unsigned)Sched_Count());
  assert_sections_balanced();

  fake_app_os_reset();
  Perf_StatAdd(&st, 7U);                     /* оновлення count / min / max / sum — одна секція */
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.enters);
  assert_sections_balanced();
}

static void test_strong_loop_name_reaches_banner(void)
{
  char  buf[160];
  FILE *tmp = tmpfile();
  int   saved;
  size_t n;

  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  App_PrintBuild();
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(buf, 1U, sizeof(buf) - 1U, tmp);
  buf[n] = '\0';
  fclose(tmp);
  TEST_ASSERT_NOT_NULL(strstr(buf, ",loop=freertos\r\n"));
  TEST_ASSERT_EQUAL_STRING("freertos", App_LoopName());
}

/* ---- ЛР5 (H03): журналом володіє AO Storage --------------------------------------- */
static void test_journal_owner_gets_events_and_commands(void)
{
  uint32_t seq = 99U;

  fake_app_os.journal_owner = true;
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_LogEvent(SL_LOG_MOTION, 7U));
  TEST_ASSERT_EQUAL_UINT8(SL_LOG_MOTION, fake_app_os.journal_type);
  TEST_ASSERT_EQUAL_UINT32(7U, fake_app_os.journal_arg);
  TEST_ASSERT_EQUAL_UINT32(SL_LOG_ID_NONE, SmartLock_LogEvent(SL_LOG_NONE, 0U));
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.journal_logs);     /* невірний тип до власника не йде */
  TEST_ASSERT_FALSE(SmartLock_StoragePoll(0U));             /* FIFO порожня: все у власника */
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.wakes[APP_TASK_STORAGE]);

  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_JournalPending());
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_JournalMaxDepth());
  TEST_ASSERT_EQUAL_UINT32(3U, SmartLock_JournalStored());
  TEST_ASSERT_EQUAL_UINT32(4U, SmartLock_JournalUnsaved());
  TEST_ASSERT_EQUAL_UINT32(5U, SmartLock_JournalDropped());
  TEST_ASSERT_EQUAL_UINT32(6U, SmartLock_JournalLastSeq());

  app_devices.flash_status = DEV_OK;
  TEST_ASSERT_TRUE(Storage_BenchCommand('d'));
  TEST_ASSERT_TRUE(Storage_BenchCommand('e'));
  TEST_ASSERT_TRUE(Storage_BenchCommand('z'));
  TEST_ASSERT_TRUE(Storage_LineCommand("LOG ERASE"));
  Storage_Dump();
  TEST_ASSERT_EQUAL_UINT(2U, fake_app_os.journal_cmds[APP_JOURNAL_DUMP]);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.journal_cmds[APP_JOURNAL_BENCH]);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.journal_cmds[APP_JOURNAL_CORRUPT]);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.journal_cmds[APP_JOURNAL_ERASE]);

  /* команда p: поля йдуть так, щоб у Flash вийшло те саме, що в ЛР4 */
  TEST_ASSERT_EQUAL_INT(DEV_OK, Storage_WriteRecord(FLASH_LOG_TEST, 5U, 0U, FLASH_LOG_NO_FRAME, &seq));
  TEST_ASSERT_EQUAL_UINT32(2U, seq);
  TEST_ASSERT_EQUAL_UINT8(SL_LOG_TEST, fake_app_os.journal_type);
  (void)Storage_WriteRecord(FLASH_LOG_PHOTO_SAVED, 2U, 0U, 5U, NULL);
  TEST_ASSERT_EQUAL_UINT8(SL_LOG_PHOTO, fake_app_os.journal_type);
  TEST_ASSERT_EQUAL_UINT32(5U, fake_app_os.journal_arg);
  TEST_ASSERT_EQUAL_UINT32(2U, fake_app_os.journal_ref);
  (void)Storage_WriteRecord(FLASH_LOG_PHOTO_FAILED, 2U, 4U, FLASH_LOG_NO_FRAME, NULL);
  TEST_ASSERT_EQUAL_UINT8(SL_LOG_PHOTO_ERR, fake_app_os.journal_type);
  TEST_ASSERT_EQUAL_UINT32(4U, fake_app_os.journal_arg);
  fake_app_os.journal_full = true;
  TEST_ASSERT_EQUAL_INT(DEV_ERR_STATE, Storage_WriteRecord(FLASH_LOG_TEST, 5U, 0U, 0U, &seq));
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.log_locks);        /* mLog бере місток, а не App */
}

/* Поки camera чекає LOG_ID, fsm (вищий пріоритет) опитує ті самі слоти */
static void fsm_polls_links(void)
{
  fake_app_os.journal_hook = NULL;
  (void)SmartLock_CameraLinkPoll(1000000U);
}

static void test_camera_result_is_logged_once_outside_critical_section(void)
{
  fake_app_os.journal_owner = true;
  TEST_ASSERT_TRUE(SmartLock_CameraLinkStart(11U, 0U));
  fake_app_os.journal_hook = fsm_polls_links;
  SmartLock_OnCameraResult(11U, 3U, SL_CAM_OK);
  TEST_ASSERT_EQUAL_UINT(1U, fake_app_os.journal_logs);
  TEST_ASSERT_EQUAL_UINT(0U, fake_app_os.journal_in_critical);
  TEST_ASSERT_EQUAL_UINT8(SL_LOG_PHOTO, fake_app_os.journal_type);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraLinkPending());

  /* журнал повний: результат лишається у слоті, fsm запише пізніше */
  TEST_ASSERT_TRUE(SmartLock_CameraLinkStart(12U, 0U));
  fake_app_os.journal_full = true;
  SmartLock_OnCameraResult(12U, 4U, SL_CAM_OK);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_CameraLinkPending());
  fake_app_os.journal_full = false;
  TEST_ASSERT_TRUE(SmartLock_CameraLinkPoll(1U));
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_CameraLinkPending());
  TEST_ASSERT_EQUAL_UINT32(12U, fake_app_os.journal_ref);
  assert_sections_balanced();
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_post_event_wakes_fsm_only_when_accepted);
  RUN_TEST(test_take_event_is_sectioned_and_logs_for_logger);
  RUN_TEST(test_evt_log_wakes_logger_and_drop_does_not);
  RUN_TEST(test_evt_flush_takes_record_in_section_and_prints_outside);
  RUN_TEST(test_log_event_wakes_storage_per_accepted_record);
  RUN_TEST(test_log_event_full_fifo_drops_without_wake);
  RUN_TEST(test_storage_poll_and_peek_are_sectioned);
  RUN_TEST(test_perf_time_and_stamp_are_sectioned);
  RUN_TEST(test_camera_result_updates_slot_in_one_section);
  RUN_TEST(test_sched_run_task_sections_are_balanced);
  RUN_TEST(test_stats_print_copies_every_counter_under_a_section);
  RUN_TEST(test_stats_reset_and_stat_add_are_sectioned_per_entry);
  RUN_TEST(test_strong_loop_name_reaches_banner);
  RUN_TEST(test_journal_owner_gets_events_and_commands);
  RUN_TEST(test_camera_result_is_logged_once_outside_critical_section);
  return UNITY_END();
}
