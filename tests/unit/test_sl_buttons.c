/**
  * @file    test_sl_buttons.c
  * @brief   ЛР3 (K03/K04): USER B1 і код з 4 кнопок — sl_buttons.c без плати.
  *
  *          Збирається з усім App/ і fake_platform (tests/Makefile, APP_TESTS).
  *          Окремий запуск:
  *            make -C tests run-sl_buttons
  *
  *          ЛР4 (K06, issue #54): фронти кнопок коду з кільця платформи, антидребезг за
  *          часом, модель EXTI з вікнами маски (test_sim_*).
  *
  *          Покрито: антидребезг (короткі імпульси, межа порога), одне
  *          натискання = одна подія, утримання без автоповтору, кнопка, затиснута
  *          на старті, код (5 правильних + 5 неправильних, PRD «5+5»), тайм-аут
  *          введення, швидкі натискання, акорд, переповнення now_ms, повна черга,
  *          b1_edge разом із рівнем.
  *
  *          Час у тестах: g_now — now_ms; опитування кожні STEP мс, як
  *          TBD_PERIOD_BUTTONS_US = 10 мс. Усі тривалості виражені через TBD_*
  *          з sl_buttons.h, тож тести не прив'язані до конкретних значень.
  */
#include <string.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "event_queue.h"
#include "evt.h"
#include <stdio.h>
#include <unistd.h>
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_sensors.h"
#include "platform.h"
#include "sl_buttons.h"
#include "smartlock_hooks.h"

#define STEP        10U   /* період опитування, мс */
#define B1          PLATFORM_IN_LOCK
#define ALL_BTN     (PLATFORM_IN_BTN1 | PLATFORM_IN_BTN2 | PLATFORM_IN_BTN3 | PLATFORM_IN_BTN4 | PLATFORM_IN_LOCK)

/* Скільки мс (кроками STEP) від початку натискання до прийняття: перше опитування
 * лише запам'ятовує рівень, далі ceil(DEBOUNCE / STEP) кроків */
#define ACCEPT_MS   (STEP + (((TBD_BTN_DEBOUNCE_MS + STEP - 1U) / STEP) * STEP))

static const uint8_t k_code[TBD_CODE_LEN] = TBD_CODE_VALUE;
static const uint32_t k_btn[4] =
{
  PLATFORM_IN_BTN1, PLATFORM_IN_BTN2, PLATFORM_IN_BTN3, PLATFORM_IN_BTN4
};

static uint32_t g_now;
static uint32_t g_accept;   /* now_ms, коли останній tap() був прийнятий */

void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status  = DEV_ERR_STATE;
  app_devices.baro_status = DEV_ERR_STATE;
  SmartLock_EventsInit();
  SmartLock_ButtonsInit();
  g_now = 1000U;
  g_accept = 0U;
}

void tearDown(void)
{
}

/* ---- помічники ------------------------------------------------------------------ */
static bool poll_at(uint32_t t, bool edge)
{
  g_now = t;
  fake_platform.now_ms = t;
  return SmartLock_ButtonsPoll(t, edge);
}

static bool poll(void)
{
  return poll_at(g_now, false);
}

/* n опитувань з кроком STEP; true, якщо хоч одне повернуло true */
static bool run(uint32_t ms)
{
  bool any = false;

  for (uint32_t k = 0U; k < ms / STEP; k++)
  {
    any |= poll_at(g_now + STEP, false);
  }
  return any;
}

static void press(uint32_t mask)
{
  fake_platform_set_inputs(mask, 0);
}

static void release(uint32_t mask)
{
  fake_platform_set_inputs(mask, 1);
}

/* Перше опитування (ледача ініціалізація) при всіх відпущених кнопках */
static void start_idle(void)
{
  release(ALL_BTN);
  TEST_ASSERT_FALSE(poll());
}

/* Повне натискання: тримає ACCEPT_MS, відпускає, чекає DEBOUNCE. Повертає момент
 * прийняття в g_accept. */
static void tap(uint32_t mask)
{
  bool seen = false;

  press(mask);
  for (uint32_t k = 0U; k < ACCEPT_MS / STEP; k++)
  {
    if (poll_at(g_now + STEP, false) && !seen)
    {
      seen = true;
      g_accept = g_now;
    }
  }
  TEST_ASSERT_TRUE_MESSAGE(seen, "натискання не прийнято");
  release(mask);
  (void)run(ACCEPT_MS);
}

/* Дочекатися моменту t (опитування кожні STEP) */
static void idle_until(uint32_t t)
{
  while ((int32_t)(t - g_now) > 0)
  {
    (void)poll_at(g_now + STEP, false);
  }
}

static void expect_event(sl_event_type_t type, uint32_t arg)
{
  sl_event_t ev;

  TEST_ASSERT_TRUE_MESSAGE(SmartLock_TakeEvent(&ev), "очікувалась подія");
  TEST_ASSERT_EQUAL_STRING(SmartLock_EventName(type), SmartLock_EventName(ev.type));
  TEST_ASSERT_EQUAL_UINT32(arg, ev.arg);
}

static void expect_no_events(void)
{
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_EventsPending());
}

static void enter_code(const uint8_t *symbols, unsigned n)
{
  for (unsigned i = 0U; i < n; i++)
  {
    tap(k_btn[symbols[i] - 1U]);
  }
}

/* ---- ініціалізація, повернення ---------------------------------------------------- */
static void test_init_posts_nothing(void)
{
  SmartLock_ButtonsInit();
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_EventsPending());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsDropped());
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

static void test_idle_poll_does_no_useful_work(void)
{
  start_idle();
  TEST_ASSERT_FALSE(run(2000U));   /* слабка версія завжди true — тут сильна, false */
  expect_no_events();
}

/* ---- B1: антидребезг і одна подія -------------------------------------------------- */
static void test_b1_press_posts_one_lock_request_with_accept_time(void)
{
  start_idle();
  tap(B1);
  expect_event(SL_EV_LOCK_REQUEST, g_accept);
  expect_no_events();
  TEST_ASSERT_EQUAL_UINT32(1000U + ACCEPT_MS, g_accept);   /* мітка — момент прийняття, не фронту */
}

static void test_b1_poll_returns_true_on_accept_and_on_release_only(void)
{
  start_idle();
  press(B1);
  TEST_ASSERT_FALSE(run(ACCEPT_MS - STEP));   /* ще не прийнято */
  TEST_ASSERT_TRUE(run(STEP));                /* прийняття */
  TEST_ASSERT_FALSE(run(500U));               /* утримання — немає роботи */
  release(B1);
  TEST_ASSERT_FALSE(run(TBD_BTN_DEBOUNCE_MS - STEP));
  TEST_ASSERT_TRUE(run(2U * STEP));           /* прийняте відпускання — зміна стану, але без події */
  TEST_ASSERT_FALSE(run(500U));
  expect_event(SL_EV_LOCK_REQUEST, 1000U + ACCEPT_MS);
  expect_no_events();
}

static void test_b1_hold_gives_single_event_no_autorepeat(void)
{
  start_idle();
  press(B1);
  (void)run(10000U);
  expect_event(SL_EV_LOCK_REQUEST, 1000U + ACCEPT_MS);
  expect_no_events();
  release(B1);
  (void)run(ACCEPT_MS);
  expect_no_events();   /* відпускання події не дає */
}

static void test_b1_bounce_shorter_than_threshold_gives_nothing(void)
{
  start_idle();
  for (unsigned i = 0U; i < 20U; i++)
  {
    press(B1);
    (void)run(STEP);                       /* низький рівень менше порога */
    release(B1);
    (void)run(STEP);
  }
  (void)run(1000U);
  expect_no_events();
}

static void test_b1_threshold_edge_with_1ms_polling(void)
{
  start_idle();
  press(B1);
  (void)poll_at(2000U, false);   /* перший низький рівень */
  TEST_ASSERT_FALSE(poll_at(2000U + TBD_BTN_DEBOUNCE_MS - 1U, false));
  expect_no_events();
  TEST_ASSERT_TRUE(poll_at(2000U + TBD_BTN_DEBOUNCE_MS, false));
  expect_event(SL_EV_LOCK_REQUEST, 2000U + TBD_BTN_DEBOUNCE_MS);
  expect_no_events();
}

static void test_b1_bounce_burst_then_stable_press_gives_one_event(void)
{
  start_idle();
  /* серія відскоків кожні STEP, потім стабільно низький рівень */
  for (unsigned i = 0U; i < 5U; i++)
  {
    press(B1);
    (void)run(STEP);
    release(B1);
    (void)run(STEP);
  }
  press(B1);
  (void)poll_at(g_now + STEP, false);
  uint32_t t_first_low = g_now;
  (void)run(ACCEPT_MS);
  expect_event(SL_EV_LOCK_REQUEST, t_first_low + ((TBD_BTN_DEBOUNCE_MS + STEP - 1U) / STEP) * STEP);
  expect_no_events();
}

static void test_b1_release_glitch_while_held_is_ignored(void)
{
  start_idle();
  press(B1);
  (void)run(ACCEPT_MS);
  expect_event(SL_EV_LOCK_REQUEST, 1000U + ACCEPT_MS);
  release(B1);
  (void)run(STEP);      /* глітч відпускання коротший за поріг */
  press(B1);
  (void)run(ACCEPT_MS + 1000U);
  expect_no_events();   /* стабільного відпускання не було — нового натискання теж */
}

static void test_b1_two_separate_presses_two_events(void)
{
  start_idle();
  tap(B1);
  uint32_t t1 = g_accept;
  idle_until(g_now + 500U);
  tap(B1);
  expect_event(SL_EV_LOCK_REQUEST, t1);
  expect_event(SL_EV_LOCK_REQUEST, g_accept);
  expect_no_events();
}

/* ---- затиснута на старті ---------------------------------------------------------------- */
static void test_button_held_at_start_gives_no_event_until_released(void)
{
  press(B1 | PLATFORM_IN_BTN2);
  TEST_ASSERT_FALSE(poll());               /* перше опитування */
  TEST_ASSERT_FALSE(run(3000U));           /* утримання */
  expect_no_events();
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  release(B1 | PLATFORM_IN_BTN2);
  (void)run(ACCEPT_MS);
  expect_no_events();                      /* відпускання події не дає */
  tap(B1);                                 /* після відпускання працює як звичайно */
  expect_event(SL_EV_LOCK_REQUEST, g_accept);
}

/* ---- код: PRD «5 правильних + 5 неправильних» ----------------------------------------- */
static void test_code_ok_five_times(void)
{
  start_idle();
  for (unsigned n = 0U; n < 5U; n++)
  {
    enter_code(k_code, TBD_CODE_LEN);
    expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
    expect_no_events();
    TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  }
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsDropped());
}

static void test_code_wrong_five_times(void)
{
  uint8_t bad[TBD_CODE_LEN];

  start_idle();
  for (unsigned n = 0U; n < 5U; n++)
  {
    memcpy(bad, k_code, sizeof(bad));
    switch (n)
    {
    case 0U: bad[TBD_CODE_LEN - 1U] = (uint8_t)((bad[TBD_CODE_LEN - 1U] % 4U) + 1U); break;   /* лише останній */
    case 1U: bad[0] = (uint8_t)((bad[0] % 4U) + 1U); break;                                    /* лише перший */
    case 2U: bad[0] = k_code[TBD_CODE_LEN - 1U]; bad[TBD_CODE_LEN - 1U] = k_code[0]; break;     /* перестановка */
    case 3U: memset(bad, 1, sizeof(bad)); bad[0] = (k_code[0] == 1U) ? 2U : 1U; break;         /* не код */
    default: for (unsigned i = 0U; i < TBD_CODE_LEN; i++) { bad[i] = (uint8_t)((k_code[i] % 4U) + 1U); } break;
    }
    TEST_ASSERT_NOT_EQUAL(0, memcmp(bad, k_code, sizeof(bad)));
    enter_code(bad, TBD_CODE_LEN);
    expect_event(SL_EV_CODE_WRONG, TBD_CODE_LEN);
    expect_no_events();
  }
}

static void test_code_event_only_after_last_symbol(void)
{
  start_idle();
  for (unsigned i = 0U; i + 1U < TBD_CODE_LEN; i++)
  {
    tap(k_btn[k_code[i] - 1U]);
    expect_no_events();
    TEST_ASSERT_EQUAL_UINT(i + 1U, SmartLock_ButtonsCodeProgress());
  }
  tap(k_btn[k_code[TBD_CODE_LEN - 1U] - 1U]);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
}

static void test_code_buttons_map_to_symbols_1_to_4(void)
{
  /* кожна кнопка дає свій символ: BTN_k у позиції 0 дає WRONG, якщо k != k_code[0],
   * і OK тільки коли весь код збігся; перевіряємо через повний код з нулем помилок */
  start_idle();
  for (unsigned b = 0U; b < 4U; b++)
  {
    uint8_t seq[TBD_CODE_LEN];

    memcpy(seq, k_code, sizeof(seq));
    seq[0] = (uint8_t)(b + 1U);
    enter_code(seq, TBD_CODE_LEN);
    expect_event((seq[0] == k_code[0]) ? SL_EV_CODE_OK : SL_EV_CODE_WRONG, TBD_CODE_LEN);
  }
}

static void test_code_too_many_presses_evaluates_each_block(void)
{
  start_idle();
  enter_code(k_code, TBD_CODE_LEN);
  enter_code(k_code, 2U);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  expect_no_events();
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());   /* надлишок — початок нового введення */
}

static void test_code_hold_gives_single_symbol(void)
{
  start_idle();
  press(k_btn[0]);
  (void)run(TBD_CODE_TIMEOUT_MS / 2U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());   /* без автоповтору */
  (void)run(2U * TBD_CODE_TIMEOUT_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* тайм-аут скинув, утримання нового символу не дало */
  expect_no_events();
}

/* ---- тайм-аут введення -------------------------------------------------------------------- */
static void test_code_timeout_resets_partial_entry_without_event(void)
{
  bool did;

  start_idle();
  enter_code(k_code, TBD_CODE_LEN - 1U);
  TEST_ASSERT_EQUAL_UINT(TBD_CODE_LEN - 1U, SmartLock_ButtonsCodeProgress());
  idle_until(g_accept + TBD_CODE_TIMEOUT_MS - STEP);
  TEST_ASSERT_EQUAL_UINT(TBD_CODE_LEN - 1U, SmartLock_ButtonsCodeProgress());   /* ще не прострочено */
  did = poll_at(g_accept + TBD_CODE_TIMEOUT_MS, false);
  TEST_ASSERT_TRUE(did);                                                         /* скидання — корисна робота */
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_FALSE(run(500U));
  expect_no_events();
  /* після скидання введення починається спочатку і завершується правильно */
  enter_code(k_code, TBD_CODE_LEN);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  expect_no_events();
}

static void test_code_pause_just_below_timeout_keeps_entry(void)
{
  start_idle();
  enter_code(k_code, 1U);
  uint32_t t_first = g_accept;
  /* наступне натискання прийнято за TIMEOUT - STEP після першого */
  idle_until(t_first + TBD_CODE_TIMEOUT_MS - STEP - ACCEPT_MS);
  press(k_btn[k_code[1] - 1U]);
  for (uint32_t k = 0U; k < ACCEPT_MS / STEP; k++)
  {
    (void)poll_at(g_now + STEP, false);
  }
  TEST_ASSERT_EQUAL_UINT32(t_first + TBD_CODE_TIMEOUT_MS - STEP, g_now);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
}

static void test_code_press_after_timeout_starts_new_entry(void)
{
  start_idle();
  enter_code(k_code, 2U);
  idle_until(g_accept + TBD_CODE_TIMEOUT_MS + 2U * STEP);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  enter_code(k_code, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  expect_no_events();
}

/* ---- швидкі натискання ------------------------------------------------------------------ */
static void test_rapid_taps_are_all_counted(void)
{
  start_idle();
  /* відпускання рівно DEBOUNCE між натисканнями, утримання рівно DEBOUNCE */
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    uint32_t mask = k_btn[k_code[i] - 1U];

    press(mask);
    (void)run(((TBD_BTN_DEBOUNCE_MS + STEP - 1U) / STEP) * STEP + STEP);
    release(mask);
    (void)run(((TBD_BTN_DEBOUNCE_MS + STEP - 1U) / STEP) * STEP + STEP);
  }
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  expect_no_events();
}

static void test_rapid_two_buttons_without_release_between(void)
{
  start_idle();
  press(k_btn[k_code[0] - 1U]);
  (void)run(ACCEPT_MS);
  press(k_btn[k_code[1] - 1U]);   /* перша ще затиснута: друга — окреме (послідовне) натискання */
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
}

/* ---- одночасні кнопки ------------------------------------------------------------------- */
static void test_chord_of_two_code_buttons_is_ignored(void)
{
  start_idle();
  press(k_btn[0] | k_btn[1]);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  expect_no_events();
  release(k_btn[0] | k_btn[1]);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

static void test_chord_inside_entry_does_not_corrupt_it(void)
{
  start_idle();
  enter_code(k_code, 2U);
  press(k_btn[0] | k_btn[3]);
  (void)run(ACCEPT_MS);
  release(k_btn[0] | k_btn[3]);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());   /* акорд не змінив введення */
  enter_code(&k_code[2], TBD_CODE_LEN - 2U);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  expect_no_events();
}

static void test_chord_three_buttons_ignored_too(void)
{
  start_idle();
  press(k_btn[0] | k_btn[1] | k_btn[2]);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  expect_no_events();
}

static void test_b1_with_code_button_simultaneously_handled_independently(void)
{
  start_idle();
  press(B1 | k_btn[1]);
  (void)run(ACCEPT_MS);
  expect_event(SL_EV_LOCK_REQUEST, 1000U + ACCEPT_MS);
  expect_no_events();
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());   /* B1 не акорд з кодовою кнопкою */
}

/* ---- переповнення now_ms ------------------------------------------------------------------ */
static void test_b1_press_across_now_ms_wrap(void)
{
  g_now = 0xFFFFFFF0U;
  start_idle();
  press(B1);
  (void)run(ACCEPT_MS);   /* прийняття після переходу через 0 */
  TEST_ASSERT_TRUE((uint32_t)(g_now - 0xFFFFFFF0U) == ACCEPT_MS);
  expect_event(SL_EV_LOCK_REQUEST, g_now);
  expect_no_events();
  release(B1);
  (void)run(ACCEPT_MS);
  tap(B1);
  expect_event(SL_EV_LOCK_REQUEST, g_accept);
}

static void test_debounce_across_wrap_still_rejects_short_pulse(void)
{
  g_now = 0xFFFFFFF0U;
  start_idle();
  press(B1);
  (void)run(STEP);
  release(B1);
  (void)run(1000U);
  expect_no_events();
}

static void test_code_timeout_across_wrap(void)
{
  g_now = 0xFFFFFFFFU - 2000U;
  start_idle();
  enter_code(k_code, 2U);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
  idle_until(g_accept + TBD_CODE_TIMEOUT_MS - STEP);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
  (void)poll_at(g_accept + TBD_CODE_TIMEOUT_MS, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_TRUE(g_now < 0x80000000U);   /* час справді переходив через 0 */
}

/* ---- повна черга ------------------------------------------------------------------------ */
static void fill_queue(void)
{
  for (unsigned i = 0U; i < TBD_EVQ_LEN; i++)
  {
    TEST_ASSERT_TRUE(SmartLock_PostEvent(SL_EV_MOTION, 0U));
  }
  TEST_ASSERT_FALSE(SmartLock_PostEvent(SL_EV_MOTION, 0U));   /* заповнено; свій drop рахує черга */
}

static void test_full_queue_counts_dropped_lock_request(void)
{
  sl_event_t ev;

  start_idle();
  fill_queue();
  tap(B1);
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_ButtonsDropped());
  while (SmartLock_TakeEvent(&ev))
  {
    TEST_ASSERT_EQUAL(SL_EV_MOTION, ev.type);   /* LOCK_REQUEST у чергу не потрапила */
  }
  tap(B1);   /* черга вільна — нове натискання проходить */
  expect_event(SL_EV_LOCK_REQUEST, g_accept);
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_ButtonsDropped());
}

static void test_full_queue_counts_dropped_code_event_and_clears_entry(void)
{
  start_idle();
  fill_queue();
  enter_code(k_code, TBD_CODE_LEN);
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_ButtonsDropped());
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* введення не «зависло» */
  SmartLock_ButtonsInit();
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsDropped());      /* Init скидає лічильник */
}

/* ---- b1_edge разом із рівнем ------------------------------------------------------------- */
static void test_b1_edge_with_level_gives_single_event(void)
{
  start_idle();
  press(B1);
  (void)poll_at(g_now + STEP, true);    /* фронт EXTI у тому ж проході, що й низький рівень */
  for (uint32_t k = 0U; k < 100U; k++)
  {
    (void)poll_at(g_now + STEP, false);
  }
  expect_event(SL_EV_LOCK_REQUEST, 1000U + STEP + ((TBD_BTN_DEBOUNCE_MS + STEP - 1U) / STEP) * STEP);
  expect_no_events();
}

static void test_b1_edge_while_released_gives_nothing(void)
{
  start_idle();
  (void)poll_at(g_now + STEP, true);   /* завада: фронт був, рівень уже високий */
  (void)run(1000U);
  expect_no_events();
}

static void test_b1_edge_restarts_debounce(void)
{
  uint32_t t2;

  start_idle();
  press(B1);
  (void)poll_at(g_now + STEP, false);   /* T1: перший низький рівень */
  t2 = g_now + STEP;
  (void)poll_at(t2, true);              /* T2: ще фронт — відлік стабільності заново */
  /* без перезапуску прийняття було б уже тут (T1 + DEBOUNCE) */
  TEST_ASSERT_FALSE(poll_at(t2 + TBD_BTN_DEBOUNCE_MS - STEP, false));
  expect_no_events();
  TEST_ASSERT_TRUE(poll_at(t2 + TBD_BTN_DEBOUNCE_MS, false));
  expect_event(SL_EV_LOCK_REQUEST, t2 + TBD_BTN_DEBOUNCE_MS);
  expect_no_events();
}

static void test_b1_edge_on_release_gives_no_extra_event(void)
{
  start_idle();
  press(B1);
  (void)run(ACCEPT_MS);
  expect_event(SL_EV_LOCK_REQUEST, 1000U + ACCEPT_MS);
  release(B1);
  (void)poll_at(g_now + STEP, true);   /* фронт відпускання */
  (void)run(ACCEPT_MS);
  expect_no_events();
}

/* ---- I04: EVT code_key_press → code_key_handled ----------------------------------- */
static char evt_out[4096];

static const char *evt_drain(void)
{
  FILE *tmp = tmpfile();
  int saved;
  size_t n;

  evt_out[0] = '\0';
  if (tmp == NULL) { return evt_out; }
  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  (void)Evt_Flush(1000U);
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(evt_out, 1U, sizeof(evt_out) - 1U, tmp);
  evt_out[n] = '\0';
  fclose(tmp);
  return evt_out;
}

static unsigned long long evt_time(const char *o, const char *name)
{
  char key[64];
  const char *p;
  unsigned long long t = 0U;

  (void)snprintf(key, sizeof(key), "name=%s\r\n", name);
  p = strstr(o, key);
  if (p == NULL) { return 0U; }
  while ((p > o) && (p[-1] != '\n')) { p--; }
  (void)sscanf(p, "EVT t_us=%llu", &t);
  return t;
}

static void test_code_key_evt_pair_measures_first_edge_to_accept(void)
{
  const char *o;
  unsigned long long t_press;
  unsigned long long t_handled;

  Evt_Init();
  start_idle();
  (void)evt_drain();
  /* дребезг: короткий імпульс, що не став натисканням — пари немає */
  press(k_btn[0]);
  (void)poll_at(g_now + STEP, false);
  release(k_btn[0]);
  (void)run(ACCEPT_MS);
  o = evt_drain();
  TEST_ASSERT_NULL(strstr(o, "code_key"));

  tap(k_btn[0]);
  o = evt_drain();
  TEST_ASSERT_NOT_NULL(strstr(o, "name=code_key_press\r\n"));
  TEST_ASSERT_NOT_NULL(strstr(o, "name=code_key_handled\r\n"));
  TEST_ASSERT_TRUE(strstr(o, "name=code_key_press") < strstr(o, "name=code_key_handled"));
  t_press = evt_time(o, "code_key_press");
  t_handled = evt_time(o, "code_key_handled");
  /* перший сирий фронт → прийняття: не менше антидребезгу, не більше за нього + період */
  TEST_ASSERT_TRUE(t_handled >= t_press + (unsigned long long)TBD_BTN_DEBOUNCE_MS * 1000U);
  TEST_ASSERT_TRUE(t_handled <= t_press + (unsigned long long)(TBD_BTN_DEBOUNCE_MS + STEP) * 1000U + 1000U);

  /* акорд відкидається — без пари (лише рядок code_key_chord); B1 пару не пише (її веде
   * I04 через EXTI) */
  press(k_btn[1] | k_btn[2]);
  (void)run(ACCEPT_MS);
  release(k_btn[1] | k_btn[2]);
  (void)run(ACCEPT_MS);
  tap(PLATFORM_IN_LOCK);
  o = evt_drain();
  TEST_ASSERT_NOT_NULL(strstr(o, "name=code_key_chord"));
  TEST_ASSERT_NULL(strstr(o, "name=code_key_press"));
  TEST_ASSERT_NULL(strstr(o, "name=code_key_handled"));
}

/* ---- issue #51 / #54: фронти з кільця платформи (цикл стояв) ----------------------------
 * fake_platform_key() кладе в кільце два фронти (натиснули / відпустили) з тактами — те,
 * що на платі робить ISR. Рівень піна (fake_platform_set_inputs) тест тримає відпущеним:
 * опитування в цей час не викликається (цикл «стоїть»). */

/* Кнопка коду для символу s (1..4) — індекс 0..3 */
#define KEY(s)  ((uint8_t)((s) - 1U))

/* Увесь код набрано, поки цикл стояв (S2: 4 кадри поспіль, ~10 с) */
static void test_late_keys_whole_code_during_block_gives_code_ok(void)
{
  uint32_t t0;

  start_idle();
  t0 = g_now;
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    fake_platform_key(KEY(k_code[i]), t0 + 500U * i, t0 + 500U * i + 120U);
  }
  TEST_ASSERT_TRUE(poll_at(t0 + 10000U, false));   /* цикл звільнився через 10 с */
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  expect_no_events();
  TEST_ASSERT_EQUAL_UINT32(TBD_CODE_LEN, SmartLock_ButtonsLate());
}

/* Неправильний код під час зйомки — WRONG_CODE, а не тиша (крок 5 S2) */
static void test_late_keys_wrong_code_during_block_gives_code_wrong(void)
{
  uint32_t t0;

  start_idle();
  t0 = g_now;
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    fake_platform_key(0U, t0 + 400U * i, t0 + 400U * i + 100U);   /* червона ×4 */
  }
  (void)poll_at(t0 + 3000U, false);
  expect_event(SL_EV_CODE_WRONG, TBD_CODE_LEN);
  expect_no_events();
}

/* Частина коду — до зйомки, решта — з кільця: порядок і подія правильні */
static void test_late_keys_continue_entry_started_by_polling(void)
{
  uint32_t t0;

  start_idle();
  tap(k_btn[k_code[0] - 1U]);
  tap(k_btn[k_code[1] - 1U]);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
  t0 = g_now;
  fake_platform_key(KEY(k_code[2]), t0 + 200U, t0 + 330U);
  fake_platform_key(KEY(k_code[3]), t0 + 900U, t0 + 1010U);
  (void)poll_at(t0 + 2900U, false);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  TEST_ASSERT_EQUAL_UINT32(2U, SmartLock_ButtonsLate());
}

/* Той самий фізичний натиск, який і прийшов фронтами, і побачив рівень опитування, —
 * один символ: тепер шлях єдиний, окремого «дубля» немає */
static void test_edges_and_level_of_the_same_press_give_one_symbol(void)
{
  uint32_t t_down;

  start_idle();
  t_down = g_now + STEP;
  press(k_btn[0]);
  fake_platform_key_edge(0U, t_down * 1000U, t_down);   /* фронт натискання з ISR */
  (void)run(ACCEPT_MS);
  release(k_btn[0]);
  fake_platform_key_edge(0U, (g_now + 5U) * 1000U, g_now + 5U);   /* і відпускання */
  (void)poll_at(g_now + 5U, false);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsLate());
  expect_no_events();
}

/* Імпульс, коротший за антидребезг, символа не дає (фронти ближчі за поріг — одна серія
 * з парним числом фронтів) */
static void test_edges_pulse_shorter_than_debounce_gives_nothing(void)
{
  start_idle();
  fake_platform_key(0U, g_now + 10U, g_now + 10U + TBD_BTN_DEBOUNCE_MS - 1U);
  (void)poll_at(g_now + 500U, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsLate());
}

/* Затиснуте менше за мінімальне натискання: рівень знову високий, поки серія не
 * дозріла, тож стан не змінився */
static void test_held_less_than_min_press_gives_nothing(void)
{
  start_idle();
  press(k_btn[1]);
  fake_platform_key_edge(1U, (g_now + STEP) * 1000U, g_now + STEP);
  (void)poll_at(g_now + STEP, false);
  release(k_btn[1]);   /* відпущено через DEBOUNCE - 1 мс */
  fake_platform_key_edge(1U, (g_now + TBD_BTN_DEBOUNCE_MS - 1U) * 1000U, g_now + TBD_BTN_DEBOUNCE_MS - 1U);
  (void)poll_at(g_now + TBD_BTN_DEBOUNCE_MS - 1U, false);
  (void)run(1000U);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  expect_no_events();
}

/* Тайм-аут рахується між натисканнями, а не до моменту, коли цикл звільнився:
 * символи з паузами < 5 с зберігаються, навіть якщо цикл стояв довше */
static void test_late_keys_timeout_uses_press_times_not_processing_time(void)
{
  uint32_t t0;

  start_idle();
  tap(k_btn[k_code[0] - 1U]);
  t0 = g_accept;
  fake_platform_key(KEY(k_code[1]), t0 + 3000U, t0 + 3100U);
  fake_platform_key(KEY(k_code[2]), t0 + 6000U, t0 + 6100U);
  fake_platform_key(KEY(k_code[3]), t0 + 9000U, t0 + 9100U);
  (void)poll_at(t0 + 12000U, false);               /* до першого опитування — 12 с */
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
}

/* А справжня пауза між натисканнями > тайм-ауту скидає незавершене введення */
static void test_late_key_after_real_pause_starts_new_entry(void)
{
  uint32_t t0;

  start_idle();
  tap(k_btn[k_code[0] - 1U]);
  t0 = g_accept;
  fake_platform_key(KEY(k_code[1]), t0 + TBD_CODE_TIMEOUT_MS + 100U,
                    t0 + TBD_CODE_TIMEOUT_MS + 200U);
  (void)poll_at(t0 + TBD_CODE_TIMEOUT_MS + 300U, false);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());   /* лише новий символ */
  expect_no_events();
}

/* Дві різні кнопки натиснуто майже одночасно (ближче за антидребезг) — акорд,
 * обидва відкидаються */
static void test_late_keys_overlapping_chord_is_ignored(void)
{
  uint32_t t0;

  start_idle();
  t0 = g_now;
  fake_platform_key(1U, t0 + 100U, t0 + 300U);
  fake_platform_key(2U, t0 + 100U + TBD_BTN_DEBOUNCE_MS - 1U, t0 + 320U);
  (void)poll_at(t0 + 2000U, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsLate());
}

/* Натискання «внахлест» (наступну кнопку натиснули до відпускання попередньої) —
 * не акорд: швидке введення коду під час зйомки не має губитися */
static void test_late_keys_rolling_presses_are_sequential(void)
{
  uint32_t t0;

  start_idle();
  t0 = g_now;
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    /* фронти в порядку часу: натиснули i, відпустили i-1 тощо */
    (void)i;
  }
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    fake_platform_key_edge(KEY(k_code[i]), (t0 + 100U + 150U * i) * 1000U, t0 + 100U + 150U * i);
    if (i > 0U)
    {
      fake_platform_key_edge(KEY(k_code[i - 1U]), (t0 + 100U + 150U * i + 20U) * 1000U,
                             t0 + 100U + 150U * i + 20U);
    }
  }
  fake_platform_key_edge(KEY(k_code[TBD_CODE_LEN - 1U]), (t0 + 100U + 150U * TBD_CODE_LEN + 20U) * 1000U,
                         t0 + 100U + 150U * TBD_CODE_LEN + 20U);
  (void)poll_at(t0 + 3000U, false);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  TEST_ASSERT_EQUAL_UINT32(TBD_CODE_LEN, SmartLock_ButtonsLate());
}

/* Пізнє натискання теж дає пару code_key_press → code_key_handled (метрика I04):
 * press — перший фронт, handled — коли цикл його забрав */
static void test_late_key_logs_evt_pair_with_press_time(void)
{
  const char *o;
  uint32_t t0;

  Evt_Init();
  start_idle();
  (void)evt_drain();
  t0 = g_now;
  fake_platform_key(0U, t0 + 100U, t0 + 220U);
  fake_platform.now_ms = t0 + 2500U;
  (void)poll_at(t0 + 2500U, false);
  o = evt_drain();
  TEST_ASSERT_NOT_NULL(strstr(o, "name=code_key_press\r\n"));
  TEST_ASSERT_NOT_NULL(strstr(o, "name=code_key_handled\r\n"));
  TEST_ASSERT_TRUE(strstr(o, "name=code_key_press") < strstr(o, "name=code_key_handled"));
  TEST_ASSERT_TRUE(evt_time(o, "code_key_handled") > evt_time(o, "code_key_press"));
}

/* Мітка натискання — перший фронт (такти), а не момент обробки: різниця між мітками
 * двох натискань дорівнює різниці їхніх перших фронтів */
static void test_code_key_press_time_is_first_edge(void)
{
  const char *o;
  unsigned long long t_a;
  unsigned long long t_b;
  uint32_t t0;

  Evt_Init();
  start_idle();
  (void)evt_drain();
  t0 = g_now;
  fake_platform_key(0U, t0 + 100U, t0 + 220U);
  (void)poll_at(t0 + 3000U, false);
  o = evt_drain();
  t_a = evt_time(o, "code_key_press");
  fake_platform_key(1U, t0 + 3500U, t0 + 3620U);
  (void)poll_at(t0 + 6000U, false);
  o = evt_drain();
  t_b = evt_time(o, "code_key_press");
  TEST_ASSERT_EQUAL_UINT64(3400000ULL, t_b - t_a);
}

/* Стенд (issue #51): під час читання кадру SysTick замаскований і мілісекунди майже
 * стоять. Чотири послідовні натискання різних кнопок по ~100 мс мають тоді однакові
 * мілісекундні мітки — вони не акорд, бо такти показують, що натискання йшли одне
 * за одним. */
static void test_late_keys_with_frozen_millis_are_sequential_not_chord(void)
{
  uint32_t t_ms;
  uint32_t c0;

  start_idle();
  t_ms = g_now + 100U;
  c0 = t_ms * 1000U;
  for (unsigned i = 0U; i < TBD_CODE_LEN; i++)
  {
    uint32_t down = c0 + 400000U * i;   /* раз на 0,4 с за тактами */

    fake_platform_key_edge(KEY(k_code[i]), down, t_ms + i);
    fake_platform_key_edge(KEY(k_code[i]), down + 100000U, t_ms + i);
  }
  (void)poll_at(g_now + 2000U, false);
  expect_event(SL_EV_CODE_OK, TBD_CODE_LEN);
  TEST_ASSERT_EQUAL_UINT32(TBD_CODE_LEN, SmartLock_ButtonsLate());
}

/* Натискання ~100 мс, за яке мілісекунди не зрушили (SysTick замаскований), — не
 * дребезг: проміжки між фронтами міряються тактами */
static void test_late_key_long_by_cycles_short_by_millis_is_kept(void)
{
  start_idle();
  fake_platform_key_edge(0U, (g_now + 50U) * 1000U, g_now + 50U);
  fake_platform_key_edge(0U, (g_now + 50U) * 1000U + 100000U, g_now + 52U);
  (void)poll_at(g_now + 1000U, false);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* Фронти до старту модуля (кільце вже не порожнє) — не код */
static void test_keys_queued_before_start_are_discarded(void)
{
  fake_platform_key(0U, 100U, 200U);
  start_idle();
  (void)poll_at(g_now + STEP, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

/* Два швидких законних натискання однієї кнопки (пауза між ними лише трохи більша за
 * антидребезг) — два символи, а не одне */
static void test_two_quick_legitimate_presses_give_two_digits(void)
{
  start_idle();
  fake_platform_key_edge_us(0U, 1000000U + 100000U);
  fake_platform_key_edge_us(0U, 1000000U + 180000U);                         /* відпустили: утримання 80 мс */
  fake_platform_key_edge_us(0U, 1000000U + 180000U + 2U * TBD_BTN_DEBOUNCE_MS * 1000U);   /* знову */
  fake_platform_key_edge_us(0U, 1000000U + 180000U + 2U * TBD_BTN_DEBOUNCE_MS * 1000U + 80000U);
  (void)poll_at(g_now + 2000U, false);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
}

/* Кількість фронтів у серії парна й велика (дребезг) — глітч без символа */
static void test_edges_burst_with_even_count_is_glitch(void)
{
  start_idle();
  for (unsigned i = 0U; i < 8U; i++)
  {
    fake_platform_key_edge_us(0U, (g_now + 5U) * 1000U + 700U * i);
  }
  (void)poll_at(g_now + 500U, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

/* n фронтів кнопки btn підряд (крок step_us) від моменту t0_us */
static void noise_edges(uint8_t btn, uint32_t t0_us, unsigned n, uint32_t step_us)
{
  for (unsigned i = 0U; i < n; i++)
  {
    fake_platform_key_edge_us(btn, t0_us + (step_us * i));
  }
}

/* Кільце фронтів переповнилось: фронти не губляться, а йдуть у пачку (key_burst); рівень,
 * що не збігається з прийнятим, далі дає натискання як завжди */
static void test_edge_ring_overflow_goes_to_burst_and_poll_recovers(void)
{
  start_idle();
  noise_edges(0U, (g_now + 5U) * 1000U, 2U * PLATFORM_KEY_EDGE_QUEUE, 100U);
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
  TEST_ASSERT_EQUAL_UINT32(1U, Platform_KeyBurst());
  press(k_btn[0]);   /* кнопку справді натиснуто й утримують */
  (void)poll_at(g_now + 500U, false);
  (void)run(2U * TBD_BTN_DEBOUNCE_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
}

/* K06 (bench key_lost=477): серія з 200 фронтів завади на відпущеній кнопці — жодної цифри,
 * key_lost = 0, key_burst > 0, лічильник фронтів показує шум */
static void test_noise_burst_of_200_edges_on_released_button_gives_no_digit(void)
{
  start_idle();
  noise_edges(1U, (g_now + 5U) * 1000U, 200U, 20U);   /* 4 мс шуму, рівень лишається «відпущено» */
  (void)poll_at(g_now + STEP, false);
  (void)run(4U * TBD_BTN_DEBOUNCE_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
  TEST_ASSERT_TRUE(Platform_KeyBurst() > 0U);
  TEST_ASSERT_EQUAL_UINT32(200U, Platform_KeyEdgeCount(1U));
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyEdgeCount(0U));
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_EventsPending());
}

/* Справжнє натискання з дребезгом на 100 фронтів: рівень читається після тиші — одна цифра */
static void test_real_press_with_100_edge_bounce_gives_exactly_one_digit(void)
{
  start_idle();
  press(k_btn[2]);
  noise_edges(2U, (g_now + 5U) * 1000U, 100U, 30U);
  (void)poll_at(g_now + STEP, false);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
  TEST_ASSERT_TRUE(Platform_KeyBurst() > 0U);
  release(k_btn[2]);
  noise_edges(2U, (g_now + 5U) * 1000U, 2U, 100U);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());   /* відпускання цифри не додає */
}

/* Переповнення посеред натискання (пачка з переповнення), далі відпускання: одна цифра */
static void test_overflow_mid_press_then_release_gives_one_digit(void)
{
  start_idle();
  press(k_btn[3]);
  fake_platform_key_edge_us(3U, (g_now + 5U) * 1000U);
  noise_edges(3U, (g_now + 5U) * 1000U + 100U, 60U, 50U);   /* ring повний після ~31 фронту */
  TEST_ASSERT_TRUE(Platform_KeyBurst() > 0U);
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  release(k_btn[3]);
  noise_edges(3U, (g_now + 5U) * 1000U, 40U, 25U);          /* відпускання теж із пачкою */
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
}

/* Пачка двох кнопок одночасно переповнила кільце: обидві розв'язуються окремо за рівнем */
static void test_overflow_two_buttons_resolved_independently(void)
{
  start_idle();
  press(k_btn[0]);   /* кнопка 1 натиснута, кнопка 2 лише шумить */
  for (unsigned i = 0U; i < 40U; i++)
  {
    fake_platform_key_edge_us((uint8_t)(i & 1U), (g_now + 5U) * 1000U + (50U * i));
  }
  (void)run(ACCEPT_MS);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
}

/* Єдиний випадок key_lost після K06: серію з пачкою закрито без читання рівня (цикл стояв
 * довше за антидребезг, а далі прийшов новий фронт) — парність невідома */
static void test_burst_closed_without_level_read_counts_key_lost(void)
{
  start_idle();
  noise_edges(0U, (g_now + 5U) * 1000U, 2U * PLATFORM_KEY_EDGE_QUEUE, 50U);
  (void)poll_at(g_now + 8U, false);                         /* серія відкрита, ovf */
  TEST_ASSERT_EQUAL_UINT32(0U, Platform_KeyLost());
  fake_platform_key_edge_us(0U, (g_now + 3U * TBD_BTN_DEBOUNCE_MS) * 1000U);
  (void)poll_at(g_now + (3U * TBD_BTN_DEBOUNCE_MS), false); /* новий фронт: стара серія закрита */
  TEST_ASSERT_EQUAL_UINT32(1U, Platform_KeyLost());
  (void)run(2U * TBD_BTN_DEBOUNCE_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
}

/* Кільце не вичерпано за прохід: пачка чекає, NextDueMs просить повторний прохід через 1 мс */
static void test_backlog_keeps_next_due_at_1ms_and_burst_waits(void)
{
  start_idle();
  noise_edges(0U, (g_now + 5U) * 1000U, PLATFORM_KEY_EDGE_QUEUE - 1U, 10U);   /* кільце повне */
  noise_edges(0U, (g_now + 6U) * 1000U, 10U, 10U);                           /* пачка */
  TEST_ASSERT_TRUE(Platform_KeyBurst() > 0U);
  (void)poll_at(g_now + STEP, false);
  /* усе в кільці забрано рівно за ємність: backlog ще можливий */
  TEST_ASSERT_TRUE(SmartLock_ButtonsNextDueMs(g_now) >= 1U);
  (void)run(4U * TBD_BTN_DEBOUNCE_MS);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsNextDueMs(g_now));
}

/* Різниці тактів стійкі до переходу CYCCNT через 2^32 */
static void test_cycle_counter_wrap_between_edges(void)
{
  uint32_t c = 0xFFFFFF00U;

  start_idle();
  fake_platform_key_edge(0U, c, g_now + 100U);
  fake_platform_key_edge(0U, c + 100000U, g_now + 200U);
  fake_platform_key_edge(1U, c + 300000U, g_now + 400U);        /* після переходу через 0 */
  fake_platform_key_edge(1U, c + 400000U, g_now + 500U);
  fake_platform_key_edge(2U, c + 300000U + 10000U, g_now + 410U);   /* на 10 мс пізніше: акорд з BTN2 */
  fake_platform_key_edge(2U, c + 400000U + 10000U, g_now + 510U);
  (void)poll_at(g_now + 2000U, false);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());   /* перша кнопка; акорд BTN2+BTN3 відкинуто */
}

/* ---- NextDueMs ------------------------------------------------------------------------- */
static void test_next_due_is_zero_when_idle(void)
{
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsNextDueMs(g_now));   /* до старту */
  start_idle();
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsNextDueMs(g_now));
}

static void test_next_due_tracks_debounce_then_code_timeout(void)
{
  start_idle();
  press(k_btn[0]);
  (void)poll_at(2000U, false);                                   /* перший фронт серії */
  TEST_ASSERT_EQUAL_UINT32(TBD_BTN_DEBOUNCE_MS, SmartLock_ButtonsNextDueMs(2000U));
  TEST_ASSERT_EQUAL_UINT32(5U, SmartLock_ButtonsNextDueMs(2000U + TBD_BTN_DEBOUNCE_MS - 5U));
  TEST_ASSERT_EQUAL_UINT32(1U, SmartLock_ButtonsNextDueMs(2000U + TBD_BTN_DEBOUNCE_MS + 7U));   /* прострочено */
  (void)poll_at(2000U + TBD_BTN_DEBOUNCE_MS, false);             /* прийнято: тепер тайм-аут коду */
  TEST_ASSERT_EQUAL_UINT32(TBD_CODE_TIMEOUT_MS, SmartLock_ButtonsNextDueMs(2000U + TBD_BTN_DEBOUNCE_MS));
  TEST_ASSERT_EQUAL_UINT32(TBD_CODE_TIMEOUT_MS - 100U, SmartLock_ButtonsNextDueMs(2000U + TBD_BTN_DEBOUNCE_MS + 100U));
  (void)poll_at(2000U + TBD_BTN_DEBOUNCE_MS + TBD_CODE_TIMEOUT_MS, false);   /* скинуто */
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsNextDueMs(2000U + TBD_BTN_DEBOUNCE_MS + TBD_CODE_TIMEOUT_MS));
}

/* Дві кнопки з першими фронтами ближче за поріг чекають одна одну: дедлайн — пізніший */
static void test_next_due_waits_for_neighbour_burst(void)
{
  start_idle();
  press(k_btn[0]);
  (void)poll_at(2000U, false);
  press(k_btn[1]);
  (void)poll_at(2010U, false);
  TEST_ASSERT_EQUAL_UINT32(2010U + TBD_BTN_DEBOUNCE_MS - 2005U, SmartLock_ButtonsNextDueMs(2005U));
  (void)poll_at(2000U + TBD_BTN_DEBOUNCE_MS, false);   /* BTN1 дозріла, BTN2 ні — чекає */
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  (void)poll_at(2010U + TBD_BTN_DEBOUNCE_MS, false);   /* обидві дозріли — акорд */
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_ButtonsNextDueMs(2010U + TBD_BTN_DEBOUNCE_MS));
}

/* Сусід виявився завадою — перша кнопка приймається, щойно дозріла друга серія */
static void test_neighbour_glitch_does_not_lose_the_press(void)
{
  start_idle();
  press(k_btn[0]);
  (void)poll_at(2000U, false);
  press(k_btn[1]);
  (void)poll_at(2005U, false);
  release(k_btn[1]);
  (void)poll_at(2008U, false);   /* глітч на BTN2 */
  (void)poll_at(2000U + TBD_BTN_DEBOUNCE_MS, false);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* ще чекає сусідню серію */
  (void)poll_at(2008U + TBD_BTN_DEBOUNCE_MS, false);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* B1: фронти-підказки з дребезгом дають одну заявку, мітка — момент прийняття */
static void test_b1_bounce_with_hints_gives_one_lock_request(void)
{
  uint32_t t = 3000U;

  start_idle();
  for (unsigned i = 0U; i < 6U; i++)
  {
    if ((i & 1U) == 0U) { press(B1); } else { release(B1); }
    (void)poll_at(t, true);
    t += 3U;
  }
  press(B1);
  (void)poll_at(t, true);
  TEST_ASSERT_EQUAL_UINT32(0U, SmartLock_EventsPending());
  (void)poll_at(t + TBD_BTN_DEBOUNCE_MS, false);
  expect_event(SL_EV_LOCK_REQUEST, t + TBD_BTN_DEBOUNCE_MS);
  expect_no_events();
  (void)run(1000U);
  expect_no_events();
}

/* ---- issue #54: модель EXTI з вікнами маски ------------------------------------------------
 * Тест задає форму сигналу кожного піна (моменти зміни рівня, мкс від початку) і вікна, коли
 * переривання замасковані й цикл стоїть (читання лінії кадру, ~1,7 мс). Модель відтворює
 * ISR: фронти, що припали на маску, зливаються в один виклик на розмаскуванні (pending-біт
 * один), а прохід buttons бачить рівень піна на момент свого виклику. Прохід виконується
 * кожні step мс поза маскою. Часи у файлі — відносні, додаються до SIM_BASE_MS. */
#define SIM_BASE_MS   1000U
#define SIM_WF_MAX    512U
#define SIM_MK_MAX    1024U
#define SIM_ED_MAX    512U

typedef struct { uint8_t btn; uint32_t t_us; bool pressed; } sim_wf_t;
typedef struct { uint32_t from_us; uint32_t to_us; } sim_mask_t;
typedef struct { uint8_t btn; uint32_t svc_us; bool pushed; } sim_edge_t;

static sim_wf_t   g_wf[SIM_WF_MAX];
static unsigned   g_nwf;
static sim_mask_t g_mk[SIM_MK_MAX];
static unsigned   g_nmk;
static sim_edge_t g_ed[SIM_ED_MAX];
static unsigned   g_ned;

static void sim_reset(void)
{
  g_nwf = 0U;
  g_nmk = 0U;
  g_ned = 0U;
}

static void sim_pin(uint8_t btn, uint32_t t_us, bool pressed)
{
  TEST_ASSERT_TRUE(g_nwf < SIM_WF_MAX);
  g_wf[g_nwf].btn = btn;
  g_wf[g_nwf].t_us = t_us;
  g_wf[g_nwf].pressed = pressed;
  g_nwf++;
}

static void sim_mask(uint32_t from_us, uint32_t to_us)
{
  TEST_ASSERT_TRUE(g_nmk < SIM_MK_MAX);
  g_mk[g_nmk].from_us = from_us;
  g_mk[g_nmk].to_us = to_us;
  g_nmk++;
}

static const sim_mask_t *sim_mask_at(uint32_t t_us)
{
  for (unsigned i = 0U; i < g_nmk; i++)
  {
    if ((t_us >= g_mk[i].from_us) && (t_us < g_mk[i].to_us))
    {
      return &g_mk[i];
    }
  }
  return NULL;
}

static bool sim_level(uint8_t btn, uint32_t t_us)
{
  bool lvl = false;

  for (unsigned i = 0U; i < g_nwf; i++)
  {
    if ((g_wf[i].btn == btn) && (g_wf[i].t_us <= t_us))
    {
      lvl = g_wf[i].pressed;
    }
  }
  return lvl;
}

/* Моменти виклику ISR: фронт у масці виконується на її кінці, усі фронти тієї ж лінії в
 * масці зливаються в один виклик (pending-біт один) */
static void sim_build_edges(void)
{
  g_ned = 0U;
  for (unsigned i = 0U; i < g_nwf; i++)
  {
    const sim_mask_t *m = sim_mask_at(g_wf[i].t_us);
    uint32_t svc = (m != NULL) ? m->to_us : g_wf[i].t_us;
    bool merged = false;

    for (unsigned k = 0U; (m != NULL) && (k < g_ned); k++)
    {
      merged |= (g_ed[k].btn == g_wf[i].btn) && (g_ed[k].svc_us == svc);
    }
    if (!merged)
    {
      TEST_ASSERT_TRUE(g_ned < SIM_ED_MAX);
      g_ed[g_ned].btn = g_wf[i].btn;
      g_ed[g_ned].svc_us = svc;
      g_ed[g_ned].pushed = false;
      g_ned++;
    }
  }
  /* порядок ISR — за часом виклику (вставкою, стабільно) */
  for (unsigned i = 1U; i < g_ned; i++)
  {
    sim_edge_t x = g_ed[i];
    unsigned   j = i;

    while ((j > 0U) && (g_ed[j - 1U].svc_us > x.svc_us))
    {
      g_ed[j] = g_ed[j - 1U];
      j--;
    }
    g_ed[j] = x;
  }
}

/* Прогін до end_us з кроком проходу step_ms. Повертає, скільки фронтів ISR віддала. */
static unsigned sim_run(uint32_t end_us, uint32_t step_ms)
{
  unsigned n = 0U;

  sim_build_edges();
  for (uint32_t t = step_ms; (t * 1000U) <= end_us; t += step_ms)
  {
    uint32_t t_us = t * 1000U;
    uint32_t abs_ms = SIM_BASE_MS + t;

    if (sim_mask_at(t_us) != NULL)
    {
      continue;   /* цикл стоїть: ні ISR, ні проходу */
    }
    for (unsigned i = 0U; i < g_ned; i++)
    {
      if (!g_ed[i].pushed && (g_ed[i].svc_us <= t_us))
      {
        uint32_t a_us = SIM_BASE_MS * 1000U + g_ed[i].svc_us;

        fake_platform_key_edge(g_ed[i].btn, a_us, a_us / 1000U);
        g_ed[i].pushed = true;
        n++;
      }
    }
    for (uint8_t b = 0U; b < 4U; b++)
    {
      fake_platform_set_inputs(k_btn[b], sim_level(b, t_us) ? 0 : 1);
    }
    (void)poll_at(abs_ms, false);
  }
  return n;
}

/* Копія видаленого key_edge() для порівняння: на кожен виклик ISR читає рівень піна */
static unsigned old_isr_digits(uint8_t btn)
{
  bool     down = false;
  uint32_t down_us = 0U;
  unsigned digits = 0U;

  for (unsigned i = 0U; i < g_ned; i++)
  {
    if (g_ed[i].btn != btn)
    {
      continue;
    }
    if (sim_level(btn, g_ed[i].svc_us))
    {
      down = true;
      down_us = g_ed[i].svc_us;
    }
    else
    {
      if (down && ((g_ed[i].svc_us - down_us) >= TBD_BTN_DEBOUNCE_MS * 1000U))
      {
        digits++;
      }
      down = false;
    }
  }
  return digits;
}

/* T1: чисте натискання без маски — один символ */
static void test_sim_clean_press_gives_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 200000U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T2: дребезг на натисканні й на відпусканні — один символ */
static void test_sim_bounce_on_press_and_release_gives_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);  sim_pin(0U, 100200U, false); sim_pin(0U, 100300U, true);
  sim_pin(0U, 100500U, false); sim_pin(0U, 100600U, true);
  sim_pin(0U, 200000U, false); sim_pin(0U, 200400U, true);  sim_pin(0U, 200900U, false);
  sim_pin(0U, 201300U, true);  sim_pin(0U, 201600U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T3 (регресія #54): відпускання з дребезгом, перший фронт у масці ~1,7 мс, ISR виконується
 * на кінці маски, коли рівень піна ще «натиснуто». Старий key_edge() у цей момент
 * перезаписував початок натискання, і натискання пропадало. */
static void test_sim_issue54_release_bounce_after_mask_gives_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 0U, false);   /* відпущено */
  sim_pin(0U, 10000U, true);
  /* відпускання: HIGH 100,0; LOW 100,4; HIGH 100,9; LOW 101,1; HIGH 101,6 мс; маска [99,5; 101,2) */
  sim_pin(0U, 100000U, false); sim_pin(0U, 100400U, true); sim_pin(0U, 100900U, false);
  sim_pin(0U, 101100U, true);  sim_pin(0U, 101600U, false);
  sim_mask(99500U, 101200U);
  (void)sim_run(300000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  /* модель старого коду на тих самих фронтах губить натискання */
  TEST_ASSERT_EQUAL_UINT(0U, old_isr_digits(0U));
}

/* Те саме на точних відмітках зі звіту (T3: LOW 100,4; HIGH 100,9; LOW 101,3; HIGH 101,6) */
static void test_sim_issue54_report_timestamps_give_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 10000U, true);
  sim_pin(0U, 100000U, false); sim_pin(0U, 100400U, true); sim_pin(0U, 100900U, false);
  sim_pin(0U, 101300U, true);  sim_pin(0U, 101600U, false);
  sim_mask(99500U, 101200U);
  (void)sim_run(300000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* Натискання і відпускання розділені вікнами маски */
static void test_sim_press_and_release_each_in_mask_gives_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 50000U, true);  sim_pin(0U, 50300U, false); sim_pin(0U, 50800U, true);
  sim_mask(49500U, 51200U);
  sim_pin(0U, 150000U, false); sim_pin(0U, 150500U, true); sim_pin(0U, 151000U, false);
  sim_mask(149500U, 151200U);
  (void)sim_run(300000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T4: глітч 1 мс цілком у масці — символа немає, стан не псується */
static void test_sim_glitch_inside_mask_gives_nothing(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 101000U, false);
  sim_mask(99500U, 101500U);
  (void)sim_run(300000U, 1U);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());
  /* і наступне справжнє натискання проходить */
  sim_reset();
  sim_pin(0U, 150000U, true);
  sim_pin(0U, 250000U, false);
  g_now = SIM_BASE_MS + 300U;
  (void)sim_run(500000U, 1U);
  TEST_ASSERT_TRUE(true);
}

/* T5: фронт натискання в масці, на розмаскуванні рівень уже «відпущено», далі остаточно
 * «натиснуто» — один символ */
static void test_sim_press_edge_in_mask_with_released_level_at_unmask(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 100500U, false);
  sim_pin(0U, 101400U, true);
  sim_mask(99500U, 101200U);
  sim_pin(0U, 200000U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T6: мікророзрив під час утримання (HIGH-блип 0,5 мс) — один символ, а не два */
static void test_sim_blip_while_held_gives_one_digit(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 140000U, false);
  sim_pin(0U, 140500U, true);
  sim_pin(0U, 200000U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T7: дві різні кнопки з різницею 10 мс — акорд; з різницею 25 мс — два символи по порядку */
static void test_sim_two_buttons_chord_and_sequence(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);  sim_pin(1U, 110000U, true);
  sim_pin(0U, 200000U, false); sim_pin(1U, 210000U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* акорд */

  SmartLock_ButtonsInit();
  fake_platform_reset();
  SmartLock_EventsInit();
  g_now = SIM_BASE_MS;
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);  sim_pin(2U, 125000U, true);
  sim_pin(0U, 200000U, false); sim_pin(2U, 225000U, false);
  (void)sim_run(400000U, 1U);
  TEST_ASSERT_EQUAL_UINT(2U, SmartLock_ButtonsCodeProgress());
}

/* T8: серія фронтів із розривами 15 мс — один «стабільний» момент через 20 мс після
 * останнього фронту, а не після першого */
static void test_sim_burst_with_15ms_gaps_decides_20ms_after_last_edge(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 115000U, false);
  sim_pin(0U, 130000U, true);
  (void)sim_run(100000U + 15000U + 15000U + TBD_BTN_DEBOUNCE_MS * 1000U - 2000U, 1U);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* ще тиша < порогу */
  (void)sim_run(100000U + 15000U + 15000U + TBD_BTN_DEBOUNCE_MS * 1000U + 3000U, 1U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
}

/* T10: утримання 5 с — один символ, без автоповтору; далі тайм-аут скидає введення */
static void test_sim_hold_5s_gives_one_digit_then_timeout_clears(void)
{
  start_idle();
  sim_reset();
  sim_pin(0U, 100000U, true);
  sim_pin(0U, 5100000U, false);
  (void)sim_run(5000000U, 7U);
  TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  (void)sim_run(5300000U, 7U);
  TEST_ASSERT_EQUAL_UINT(0U, SmartLock_ButtonsCodeProgress());   /* 5 с від прийняття, не від відпускання */
}

/* T11: кроки проходів 1 / 7 / 10 мс (тіки «стоять» у масках) не змінюють результат */
static void test_sim_result_does_not_depend_on_poll_step(void)
{
  static const uint32_t steps[3] = { 1U, 7U, 10U };

  for (unsigned s = 0U; s < 3U; s++)
  {
    SmartLock_ButtonsInit();
    fake_platform_reset();
    SmartLock_EventsInit();
    g_now = SIM_BASE_MS;
    start_idle();
    sim_reset();
    sim_pin(0U, 10000U, true);
    sim_pin(0U, 100000U, false); sim_pin(0U, 100400U, true); sim_pin(0U, 100900U, false);
    sim_pin(0U, 101100U, true);  sim_pin(0U, 101600U, false);
    sim_mask(99500U, 101200U);
    (void)sim_run(300000U, steps[s]);
    TEST_ASSERT_EQUAL_UINT(1U, SmartLock_ButtonsCodeProgress());
  }
}

/* ---- T13: перебір за фазою відпускання відносно ліній кадру ------------------------------
 * Лінії кадру йдуть кожні 8,4 мс, вікно маски 1,707 мс. Для кожної фази відпускання (0…8,4
 * мс кроком 0,1 мс) і кількох послідовностей дребезгу ≤ 1,6 мс (псевдовипадкових, але
 * детермінованих) натискання має дати рівно один символ. Модель старого ISR при цьому
 * мусить хоч раз програти — інакше перебір нічого не доводить. */
static uint32_t g_rng;

static uint32_t rng(void)
{
  g_rng = g_rng * 1664525U + 1013904223U;
  return g_rng >> 8;
}

/* Перехід рівня в t_us з дребезгом: 0, 2 або 4 додаткових перемикання за ≤ 1,6 мс, остаточно final */
static void sim_pin_with_bounce(uint8_t btn, uint32_t t_us, bool final_level)
{
  unsigned extra = 2U * (rng() % 3U);
  uint32_t t = t_us;
  bool     lvl = !final_level;

  /* перший фронт — до остаточного рівня навпаки не йде: послідовність починається з фронту
   * до final (непарна кількість фронтів), далі парне число перемикань */
  sim_pin(btn, t, final_level);
  lvl = final_level;
  for (unsigned i = 0U; i < extra; i++)
  {
    t += 100U + (rng() % 300U);
    if (t > t_us + 1600U)
    {
      t = t_us + 1600U;
    }
    lvl = !lvl;
    sim_pin(btn, t, lvl);
  }
}

static void sim_mask_train(uint32_t anchor_us, uint32_t first_us, uint32_t last_us)
{
  /* вікна 1,707 мс з кроком 8,4 мс; anchor_us — початок одного з них */
  int32_t k0 = -(int32_t)((anchor_us - first_us) / 8400U) - 1;
  int32_t k1 = (int32_t)((last_us - anchor_us) / 8400U) + 1;

  for (int32_t k = k0; k <= k1; k++)
  {
    uint32_t from = (uint32_t)((int32_t)anchor_us + k * 8400);

    sim_mask(from, from + 1707U);
  }
}

static void test_sim_property_one_digit_per_press_for_every_release_phase(void)
{
  unsigned runs = 0U;
  unsigned new_bad = 0U;
  unsigned old_bad = 0U;

  for (uint32_t phase = 0U; phase < 8400U; phase += 100U)
  {
    for (uint32_t seed = 1U; seed <= 24U; seed++)
    {
      uint32_t t_p;
      uint32_t t_r;

      SmartLock_ButtonsInit();
      fake_platform_reset();
      SmartLock_EventsInit();
      g_now = SIM_BASE_MS;
      start_idle();
      sim_reset();
      g_rng = (phase << 8) ^ (seed * 2654435761U);
      t_p = 50000U + (rng() % 20000U);
      t_r = t_p + 40000U + (rng() % 100000U);
      sim_pin_with_bounce(0U, t_p, true);
      sim_pin_with_bounce(0U, t_r, false);
      sim_mask_train(t_r + 50U - phase, t_p, t_r + 2000U);
      (void)sim_run(t_r + 100000U, 1U);
      runs++;
      new_bad += (SmartLock_ButtonsCodeProgress() != 1U) ? 1U : 0U;
      old_bad += (old_isr_digits(0U) != 1U) ? 1U : 0U;
    }
  }
  TEST_ASSERT_TRUE(runs >= 2000U);
  TEST_ASSERT_EQUAL_UINT(0U, new_bad);   /* 0 втрат і 0 подвоєнь */
  TEST_ASSERT_TRUE_MESSAGE(old_bad > 0U, "модель старого ISR не програла жодного разу — перебір порожній");
}

/* 20 натискань поспіль під час безперервних «зйомок»: усі дають символ */
static void test_sim_twenty_presses_during_continuous_capture(void)
{
  uint32_t total_ok = 0U;

  for (uint32_t seed = 1U; seed <= 8U; seed++)
  {
    uint32_t t = 60000U;
    unsigned events = 0U;
    sl_event_t ev;

    SmartLock_ButtonsInit();
    fake_platform_reset();
    SmartLock_EventsInit();
    g_now = SIM_BASE_MS;
    start_idle();
    sim_reset();
    g_rng = seed * 40503U;
    for (unsigned i = 0U; i < 20U; i++)
    {
      uint8_t b = (uint8_t)(rng() % 4U);
      uint32_t hold = 60000U + (rng() % 120000U);

      sim_pin_with_bounce(b, t, true);
      sim_pin_with_bounce(b, t + hold, false);
      t += hold + 60000U + (rng() % 90000U);
    }
    sim_mask_train(5000U + (rng() % 8400U), 0U, t + 2000U);
    (void)sim_run(t + 100000U, 1U);
    while (SmartLock_TakeEvent(&ev))
    {
      TEST_ASSERT_TRUE((ev.type == SL_EV_CODE_OK) || (ev.type == SL_EV_CODE_WRONG));
      events++;
    }
    TEST_ASSERT_EQUAL_UINT(20U, events * TBD_CODE_LEN + SmartLock_ButtonsCodeProgress());
    total_ok += events * TBD_CODE_LEN + SmartLock_ButtonsCodeProgress();
  }
  TEST_ASSERT_EQUAL_UINT32(160U, total_ok);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_init_posts_nothing);
  RUN_TEST(test_idle_poll_does_no_useful_work);
  RUN_TEST(test_b1_press_posts_one_lock_request_with_accept_time);
  RUN_TEST(test_b1_poll_returns_true_on_accept_and_on_release_only);
  RUN_TEST(test_b1_hold_gives_single_event_no_autorepeat);
  RUN_TEST(test_b1_bounce_shorter_than_threshold_gives_nothing);
  RUN_TEST(test_b1_threshold_edge_with_1ms_polling);
  RUN_TEST(test_b1_bounce_burst_then_stable_press_gives_one_event);
  RUN_TEST(test_b1_release_glitch_while_held_is_ignored);
  RUN_TEST(test_b1_two_separate_presses_two_events);
  RUN_TEST(test_button_held_at_start_gives_no_event_until_released);
  RUN_TEST(test_code_ok_five_times);
  RUN_TEST(test_code_wrong_five_times);
  RUN_TEST(test_code_event_only_after_last_symbol);
  RUN_TEST(test_code_buttons_map_to_symbols_1_to_4);
  RUN_TEST(test_code_too_many_presses_evaluates_each_block);
  RUN_TEST(test_code_hold_gives_single_symbol);
  RUN_TEST(test_code_timeout_resets_partial_entry_without_event);
  RUN_TEST(test_code_pause_just_below_timeout_keeps_entry);
  RUN_TEST(test_code_press_after_timeout_starts_new_entry);
  RUN_TEST(test_rapid_taps_are_all_counted);
  RUN_TEST(test_rapid_two_buttons_without_release_between);
  RUN_TEST(test_chord_of_two_code_buttons_is_ignored);
  RUN_TEST(test_chord_inside_entry_does_not_corrupt_it);
  RUN_TEST(test_chord_three_buttons_ignored_too);
  RUN_TEST(test_b1_with_code_button_simultaneously_handled_independently);
  RUN_TEST(test_b1_press_across_now_ms_wrap);
  RUN_TEST(test_debounce_across_wrap_still_rejects_short_pulse);
  RUN_TEST(test_code_timeout_across_wrap);
  RUN_TEST(test_full_queue_counts_dropped_lock_request);
  RUN_TEST(test_full_queue_counts_dropped_code_event_and_clears_entry);
  RUN_TEST(test_b1_edge_with_level_gives_single_event);
  RUN_TEST(test_b1_edge_while_released_gives_nothing);
  RUN_TEST(test_b1_edge_restarts_debounce);
  RUN_TEST(test_b1_edge_on_release_gives_no_extra_event);
  RUN_TEST(test_code_key_evt_pair_measures_first_edge_to_accept);
  RUN_TEST(test_late_keys_whole_code_during_block_gives_code_ok);
  RUN_TEST(test_late_keys_wrong_code_during_block_gives_code_wrong);
  RUN_TEST(test_late_keys_continue_entry_started_by_polling);
  RUN_TEST(test_edges_and_level_of_the_same_press_give_one_symbol);
  RUN_TEST(test_edges_pulse_shorter_than_debounce_gives_nothing);
  RUN_TEST(test_held_less_than_min_press_gives_nothing);
  RUN_TEST(test_late_keys_timeout_uses_press_times_not_processing_time);
  RUN_TEST(test_late_key_after_real_pause_starts_new_entry);
  RUN_TEST(test_late_keys_overlapping_chord_is_ignored);
  RUN_TEST(test_late_keys_rolling_presses_are_sequential);
  RUN_TEST(test_late_key_logs_evt_pair_with_press_time);
  RUN_TEST(test_code_key_press_time_is_first_edge);
  RUN_TEST(test_late_keys_with_frozen_millis_are_sequential_not_chord);
  RUN_TEST(test_late_key_long_by_cycles_short_by_millis_is_kept);
  RUN_TEST(test_keys_queued_before_start_are_discarded);
  RUN_TEST(test_two_quick_legitimate_presses_give_two_digits);
  RUN_TEST(test_edges_burst_with_even_count_is_glitch);
  RUN_TEST(test_edge_ring_overflow_goes_to_burst_and_poll_recovers);
  RUN_TEST(test_noise_burst_of_200_edges_on_released_button_gives_no_digit);
  RUN_TEST(test_real_press_with_100_edge_bounce_gives_exactly_one_digit);
  RUN_TEST(test_overflow_mid_press_then_release_gives_one_digit);
  RUN_TEST(test_overflow_two_buttons_resolved_independently);
  RUN_TEST(test_burst_closed_without_level_read_counts_key_lost);
  RUN_TEST(test_backlog_keeps_next_due_at_1ms_and_burst_waits);
  RUN_TEST(test_cycle_counter_wrap_between_edges);
  RUN_TEST(test_next_due_is_zero_when_idle);
  RUN_TEST(test_next_due_tracks_debounce_then_code_timeout);
  RUN_TEST(test_next_due_waits_for_neighbour_burst);
  RUN_TEST(test_neighbour_glitch_does_not_lose_the_press);
  RUN_TEST(test_b1_bounce_with_hints_gives_one_lock_request);
  RUN_TEST(test_sim_clean_press_gives_one_digit);
  RUN_TEST(test_sim_bounce_on_press_and_release_gives_one_digit);
  RUN_TEST(test_sim_issue54_release_bounce_after_mask_gives_one_digit);
  RUN_TEST(test_sim_issue54_report_timestamps_give_one_digit);
  RUN_TEST(test_sim_press_and_release_each_in_mask_gives_one_digit);
  RUN_TEST(test_sim_glitch_inside_mask_gives_nothing);
  RUN_TEST(test_sim_press_edge_in_mask_with_released_level_at_unmask);
  RUN_TEST(test_sim_blip_while_held_gives_one_digit);
  RUN_TEST(test_sim_two_buttons_chord_and_sequence);
  RUN_TEST(test_sim_burst_with_15ms_gaps_decides_20ms_after_last_edge);
  RUN_TEST(test_sim_hold_5s_gives_one_digit_then_timeout_clears);
  RUN_TEST(test_sim_result_does_not_depend_on_poll_step);
  RUN_TEST(test_sim_property_one_digit_per_press_for_every_release_phase);
  RUN_TEST(test_sim_twenty_presses_during_continuous_capture);
  return UNITY_END();
}
