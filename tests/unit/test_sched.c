/**
  * @file    test_sched.c
  * @brief   ЛР3 (I02): каркас Super Loop без плати — планувальник (sched.c),
  *          час (perf.c), черга подій FSM (event_queue.c), таблиця задач
  *          (app_tasks.c), службові GPIO для аналізатора (I05) і точки підключення
  *          (smartlock_hooks.h), заміщені сильними модулями sl_*.c; слабкі
  *          (smartlock_hooks_weak.c) — у test_hooks_weak.c.
  *
  *          Час — fake_platform: Platform_Cycles() = now_ms · 1000 + cycles_step на
  *          кожне зчитування, 1 такт = 1 мкс (Platform_CpuHz() = 1 МГц).
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "cmd.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "perf.h"
#include "platform.h"
#include "sched.h"
#include "sl_security.h"
#include "sl_env.h"
#include "sl_buttons.h"
#include "sl_camera_link.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "smartlock_hooks.h"
#include "stats.h"

/* ---- тестові задачі --------------------------------------------------------------- */
static unsigned n_periodic;
static unsigned n_event;
static bool     event_has_work;
static uint32_t work_ms;   /* скільки «триває» periodic */

static bool periodic(void)
{
  n_periodic++;
  fake_platform.now_ms += work_ms;
  return true;
}

static bool event_task(void)
{
  n_event++;
  return event_has_work;
}

void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status  = DEV_ERR_NACK;
  app_devices.baro_status = DEV_ERR_NACK;
  n_periodic = 0U;
  n_event = 0U;
  event_has_work = false;
  work_ms = 0U;
  Perf_Init();
  Sched_Init();
}

void tearDown(void)
{
}

/* ---- perf ------------------------------------------------------------------------ */
static void test_perf_conversions_and_stats(void)
{
  perf_stat_t s = PERF_STAT_INIT("x");

  TEST_ASSERT_EQUAL_UINT32(250U, Perf_CyclesToUs(250U));
  TEST_ASSERT_EQUAL_UINT32(10000U, Perf_UsToCycles(10000U));
  TEST_ASSERT_EQUAL_UINT32(0U, Perf_StatAvg(&s));
  Perf_StatAdd(&s, 30U);
  Perf_StatAdd(&s, 10U);
  Perf_StatAdd(&s, 20U);
  TEST_ASSERT_EQUAL_UINT32(3U, s.count);
  TEST_ASSERT_EQUAL_UINT32(10U, s.min);
  TEST_ASSERT_EQUAL_UINT32(30U, s.max);
  TEST_ASSERT_EQUAL_UINT32(20U, Perf_StatAvg(&s));
  Perf_StatReset(&s);
  TEST_ASSERT_EQUAL_UINT32(0U, s.count);
}

static void test_perf_time64_survives_counter_wrap(void)
{
  /* 32-бітний лічильник при 1 МГц переповнюється за ~71,6 хв: 4 300 000 мс */
  fake_platform.now_ms = 4294000U;          /* 4 294 000 000 тактів — біля межі 2^32 */
  Perf_Init();
  fake_platform.now_ms += 2000U;             /* лічильник перейшов через 0 */
  TEST_ASSERT_EQUAL_UINT64(2000000ULL, Perf_TimeUs64());
  fake_platform.now_ms += 1000U;
  TEST_ASSERT_EQUAL_UINT64(3000000ULL, Perf_TimeUs64());
}

/* ---- планувальник ---------------------------------------------------------------- */
static void test_add_rejects_bad_tasks_and_full_table(void)
{
  TEST_ASSERT_EQUAL_INT(-1, Sched_Add("null", NULL, 0U, SCHED_NO_PROBE));
  TEST_ASSERT_EQUAL_INT(-1, Sched_Add("long", event_task, SCHED_MAX_PERIOD_US + 1U, SCHED_NO_PROBE));
  for (int i = 0; i < SCHED_MAX_TASKS; i++)
  {
    TEST_ASSERT_EQUAL_INT(i, Sched_Add("t", event_task, 0U, SCHED_NO_PROBE));
  }
  TEST_ASSERT_EQUAL_INT(-1, Sched_Add("extra", event_task, 0U, SCHED_NO_PROBE));
  TEST_ASSERT_EQUAL_INT(SCHED_MAX_TASKS, Sched_Count());
  TEST_ASSERT_NULL(Sched_Task(SCHED_MAX_TASKS));
  TEST_ASSERT_NULL(Sched_Task(-1));
}

/* ---- черга подій FSM --------------------------------------------------------------- */
static void test_event_queue_fifo_overflow_and_wait(void)
{
  sl_event_t ev;

  SmartLock_EventsInit();
  TEST_ASSERT_FALSE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_NONE, 0U));
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_COUNT, 0U));

  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_MOTION, 1U));
  TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_TAMPER, 2U));
  for (unsigned i = 2U; i < TBD_EVQ_LEN; i++)
  {
    TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_DOOR_OPEN, i));
  }
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_ENV_WARNING, 99U));   /* черга повна */
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_EventsDropped());
  TEST_ASSERT_EQUAL_UINT32(TBD_EVQ_LEN, SmartLock_EventsPosted());
  TEST_ASSERT_EQUAL_UINT(TBD_EVQ_LEN, SmartLock_EventsPending());
  TEST_ASSERT_EQUAL_UINT(TBD_EVQ_LEN, SmartLock_EventsMaxDepth());

  fake_platform.now_ms += 3U;
  TEST_ASSERT_FALSE(SmartLock_TakeEvent(NULL));
  TEST_ASSERT_TRUE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_EQUAL(SL_EV_MOTION, ev.type);
  TEST_ASSERT_EQUAL_UINT32(1U, ev.arg);
  TEST_ASSERT_TRUE(SmartLock_TakeEvent(&ev));
  TEST_ASSERT_EQUAL(SL_EV_TAMPER, ev.type);
  TEST_ASSERT_EQUAL_UINT32(3000U, SmartLock_EventsWaitStat()->max);   /* 3 мс у черзі */

  TEST_ASSERT_EQUAL_STRING("motion", SmartLock_EventName(SL_EV_MOTION));
  TEST_ASSERT_EQUAL_STRING("env_warning", SmartLock_EventName(SL_EV_ENV_WARNING));
  TEST_ASSERT_EQUAL_STRING("?", SmartLock_EventName(SL_EV_COUNT));

  SmartLock_EventsResetStats();
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_EventsDropped());
  TEST_ASSERT_EQUAL_UINT(TBD_EVQ_LEN - 2U, SmartLock_EventsMaxDepth());
}

/* ---- таблиця задач SmartLock і слабкі точки підключення --------------------------- */
static void test_app_tasks_table_order(void)
{
  /* I09: camera — подієва задача між env і storage (metrics-spec M-01);
   * ЛР4 (K03): uart → cmd + logger, mem → logger (rtos-design.md §7.1 п. 4) */
  static const char *const names[] = { "fsm", "buttons", "security", "env", "camera", "storage", "cmd", "logger" };

  AppTasks_Init();
  TEST_ASSERT_TRUE(Sched_Started());
  TEST_ASSERT_EQUAL_INT(8, Sched_Count());
  for (int i = 0; i < 8; i++)
  {
    TEST_ASSERT_EQUAL_STRING(names[i], Sched_Task(i)->name);
  }
  TEST_ASSERT_EQUAL_UINT32(PERIOD_BUTTONS_US, Sched_Task(1)->period_us);   /* K06: подієва, без періоду */
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(1)->period_us);
  TEST_ASSERT_EQUAL_UINT32(TBD_PERIOD_SECURITY_US, Sched_Task(2)->period_us);
  TEST_ASSERT_EQUAL_UINT32(TBD_PERIOD_ENV_US, Sched_Task(3)->period_us);
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(0)->period_us);
}

/* ---- I06: рядки STACK/HEAP лише при зростанні максимуму --------------------------------- */
static char out[4096];

/* Вивід довільної дії (Cmd_Execute) — для перевірки формату рядків I03 */
static const char *s_cmd_line;

static void run_cmd(void)
{
  Cmd_Execute(s_cmd_line);
}

static const char *capture_cmd(const char *line)
{
  FILE *tmp = tmpfile();
  int saved;
  size_t n;

  out[0] = '\0';
  if (tmp == NULL) { return out; }
  s_cmd_line = line;
  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  run_cmd();
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(out, 1U, sizeof(out) - 1U, tmp);
  out[n] = '\0';
  fclose(tmp);
  return out;
}

/* ---- I03: STATS і рядкові команди -------------------------------------------------- */
static void test_perf_format_helpers(void)
{
  char b[24];
  perf_stat_t s = PERF_STAT_INIT("x");

  TEST_ASSERT_EQUAL_UINT(1U, (unsigned)Perf_FormatU64(b, sizeof(b), 0U));
  TEST_ASSERT_EQUAL_STRING("0", b);
  TEST_ASSERT_EQUAL_UINT(20U, (unsigned)Perf_FormatU64(b, sizeof(b), 18446744073709551615ULL));
  TEST_ASSERT_EQUAL_STRING("18446744073709551615", b);
  TEST_ASSERT_EQUAL_UINT(0U, (unsigned)Perf_FormatU64(b, 3U, 12345U));   /* не вміщається */
  TEST_ASSERT_EQUAL_STRING("", b);
  TEST_ASSERT_EQUAL_UINT(0U, (unsigned)Perf_FormatU64(b, 0U, 1U));
  TEST_ASSERT_EQUAL_INT32(-5, Perf_CyclesToUsSigned(-5));                 /* 1 такт = 1 мкс */

  Perf_StatAdd(&s, 100U);
  Perf_StatAdd(&s, 300U);
  (void)Perf_FormatStat(b, sizeof(b), &s, false);
  TEST_ASSERT_EQUAL_STRING_LEN("STAT name=x n=2 min_us=", b, 22U);
  {
    char l[96];

    (void)Perf_FormatStat(l, sizeof(l), &s, false);
    TEST_ASSERT_EQUAL_STRING("STAT name=x n=2 min_us=100 avg_us=200 max_us=300", l);
    (void)Perf_FormatStat(l, sizeof(l), &s, true);
    TEST_ASSERT_EQUAL_STRING("STAT name=x n=2 min_cyc=100 avg_cyc=200 max_cyc=300", l);
  }
}

static void test_line_commands(void)
{
  const char *o;

  AppTasks_Init();
  fake_platform.now_ms = 1234U;
  o = capture_cmd("PING 7");
  TEST_ASSERT_EQUAL_STRING("PONG seq=7 t_us=1234000\r\n", o);
  o = capture_cmd("MEM");
  TEST_ASSERT_EQUAL_STRING("STACK reserved=1024 used=0 free=1024\r\nHEAP arena=0 used=0 free=0\r\n", o);
  o = capture_cmd("HELP");
  TEST_ASSERT_NOT_NULL(strstr(o, "STATS [RAW|RESET] | MEM | PING <n> | MARK <n> | VER | HELP"));
  o = capture_cmd("VER");   /* I10: рядок BUILD з git-хешем */
  TEST_ASSERT_EQUAL_STRING("BUILD,fw=SmartLock,lab=LR3,git=" GIT_HASH ",cpu_hz=1000000,loop=superloop\r\n", o);
  o = capture_cmd("FOO");
  TEST_ASSERT_EQUAL_STRING("# unknown command 'FOO', HELP for list\r\n", o);
}

/* ---- I04: EVT — формат, 64-бітний час, кільцевий буфер ---------------------------- */
static void test_evt_format_ring_and_drop(void)
{
  char line[96];

  Evt_Init();
  (void)Evt_Format(line, sizeof(line), 4294967296000ULL, "x", EVT_NOARG);
  TEST_ASSERT_EQUAL_STRING("EVT t_us=4294967296000 name=x", line);   /* > 32 біт */
  (void)Evt_Format(line, sizeof(line), 5U, "mark", 3U);
  TEST_ASSERT_EQUAL_STRING("EVT t_us=5 name=mark_3", line);   /* без пробілу: \\S+ */

  for (unsigned i = 0U; i < EVT_RING_LEN + 3U; i++)
  {
    Evt_LogArg("e", i);
  }
  TEST_ASSERT_EQUAL_UINT(EVT_RING_LEN, Evt_Pending());
  TEST_ASSERT_EQUAL_UINT32(3U, Evt_Dropped());          /* старі записи цінніші */
}

/* ---- ЛР4 (K03): Sched_RunTask і проходи AppTasks_*Pass() --------------------------- */
static void test_run_task_bookkeeping_matches_run_once(void)
{
  (void)Sched_Add("evt", event_task, 0U, SCHED_NO_PROBE);
  (void)Sched_Add("per", periodic, 10000U, SCHED_NO_PROBE);
  Sched_Start();

  TEST_ASSERT_FALSE(Sched_RunTask(-1));
  TEST_ASSERT_FALSE(Sched_RunTask(2));
  TEST_ASSERT_EQUAL_UINT(0U, n_event);

  /* подієва без роботи: polls++, у exec не йде */
  TEST_ASSERT_FALSE(Sched_RunTask(0));
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(0)->polls);
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(0)->exec.count);
  event_has_work = true;
  TEST_ASSERT_TRUE(Sched_RunTask(0));
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(0)->exec.count);
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(0)->jit_n);   /* без періоду — без джитера */

  /* періодична: на сітці (10, 20 мс) — джитер 0; прохід за подією посеред періоду
   * (22 мс, до вузла 30 мс ще 8 мс > півперіоду) у джитер не йде, вузол не зсувається */
  fake_platform.now_ms = 10U;
  TEST_ASSERT_TRUE(Sched_RunTask(1));
  fake_platform.now_ms = 20U;
  (void)Sched_RunTask(1);
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(1)->jit_n);
  fake_platform.now_ms = 22U;
  (void)Sched_RunTask(1);
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(1)->jit_n);
  TEST_ASSERT_EQUAL_UINT32(3U, Sched_Task(1)->exec.count);   /* періодичний прохід — завжди робота */
  fake_platform.now_ms = 30U;
  (void)Sched_RunTask(1);
  TEST_ASSERT_EQUAL_UINT32(2U, Sched_Task(1)->jit_n);
  TEST_ASSERT_EQUAL_INT32(0, Sched_Task(1)->jit_min);
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Task(1)->missed);

  /* трохи раніше вузла (в межах півперіоду) — теж «за розкладом» */
  fake_platform.now_ms = 38U;
  (void)Sched_RunTask(1);
  TEST_ASSERT_EQUAL_UINT32(3U, Sched_Task(1)->jit_n);
  TEST_ASSERT_EQUAL_INT32(-2000, Sched_Task(1)->jit_min);   /* 30 → 38: 8 мс замість 10 */

  /* пропуск кількох періодів — «missed», без боргу */
  fake_platform.now_ms = 100U;
  (void)Sched_RunTask(1);
  TEST_ASSERT_EQUAL_UINT32(1U, Sched_Task(1)->missed);
  TEST_ASSERT_EQUAL_UINT32(0U, Sched_Loops());   /* лічильник проходів Super Loop не чіпає */
}

static void test_run_task_closes_cpu_window(void)
{
  (void)Sched_Add("per", periodic, 100000U, SCHED_NO_PROBE);
  Sched_Start();
  work_ms = 100U;   /* кожен запуск — 100 мс роботи */

  for (uint32_t ms = 100U; ms <= 1100U; ms += 100U)
  {
    fake_platform.now_ms = ms;
    (void)Sched_RunTask(0);
  }
  TEST_ASSERT_TRUE(Sched_CpuStat()->count >= 1U);
  TEST_ASSERT_TRUE(Sched_CpuLastPm() <= 1000U);   /* вікно, не більше 100 % (витіснення обрізається) */
  TEST_ASSERT_TRUE(Sched_CpuLastPm() > 0U);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_perf_conversions_and_stats);
  RUN_TEST(test_perf_time64_survives_counter_wrap);
  RUN_TEST(test_add_rejects_bad_tasks_and_full_table);
  RUN_TEST(test_event_queue_fifo_overflow_and_wait);
  RUN_TEST(test_app_tasks_table_order);
  RUN_TEST(test_evt_format_ring_and_drop);
  RUN_TEST(test_perf_format_helpers);
  RUN_TEST(test_line_commands);
  RUN_TEST(test_run_task_bookkeeping_matches_run_once);
  RUN_TEST(test_run_task_closes_cpu_window);
  return UNITY_END();
}
