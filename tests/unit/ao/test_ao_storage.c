/**
  * @file    test_ao_storage.c
  * @brief   ЛР5: AO Storage на справжньому QP/C: журнал, черга, вивід, відмови.
  */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "ao_client.h"
#include "ao_flash.h"
#include "ao_log.h"
#include "ao_storage.h"
#include "busy_flash.h"
#include "capture_gate.h"
#include "fake_console.h"
#include "fake_delay.h"
#include "fake_platform.h"
#include "fake_w25q64.h"
#include "ao_host.h"
#include "storage.h"

static ao_client_t lock;
static w25q64_t    dev;
static flash_log_t jlog;

static void start(bool ready)
{
    while (App_CaptureActive())   /* вікно, лишене тестом, що впав */
    {
        CaptureGate_End();
    }
    ao_host_reset(40U, 16U);
    fake_console_start(1U, 32U);
    Storage_AoCtor(&jlog, ready, jlog.next_seq);
    ao_host_start(AO_Storage, 3U, 20U);
    ao_client_start(&lock, 7U, 20U);
    Flash_ctor(&dev);
    ao_host_start(AO_Flash, 8U, 4U);
    (void)ao_host_run();
}

void setUp(void)
{
    fake_platform_reset();
    busy_flash_reset();
    /* Монтування — до старту AO, блокувальне, як Storage_Init() на платі */
    busy_flash_erase_ms = 0U;
    busy_flash_program_ms = 0U;
    TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_init(&dev, busy_flash_bus(), fake_delay_ms));
    TEST_ASSERT_EQUAL_INT(DEV_OK, flash_log_mount(&jlog, &dev));
    busy_flash_erase_ms = 64U;
    busy_flash_program_ms = 1U;
    fake_delay_reset();
    start(true);
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, busy_flash_violations, "команда під час BUSY");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, fake_delay_calls, "AO чекав у затримці");
}

static bool store(sl_log_type_t type, uint32_t arg, uint32_t ref, uint16_t tag)
{
    sl_log_rec_t r = { 0U, Platform_Millis(), arg, ref, (uint8_t)type };

    return Storage_post(&lock.super, tag, &r);
}

static void command(journal_cmd_t cmd)
{
    LogCmdEvt *e = Q_NEW(LogCmdEvt, LOG_CMD_SIG);

    e->cmd = (uint8_t)cmd;
    QACTIVE_POST(AO_Storage, &e->super, NULL);
}

/* Перезапуск МК: новий flash_log_mount() з тієї самої Flash */
static void remount(flash_log_t *l)
{
    ao_host_ms(500U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, flash_log_mount(l, &dev));
    TEST_ASSERT_EQUAL_INT(FLASH_LOG_MOUNTED, l->mount_result);
}

static unsigned count_lines(char const *prefix)
{
    unsigned n = 0U;

    for (char const *p = fake_console_text; (p = strstr(p, prefix)) != NULL; p++)
    {
        n++;
    }
    return n;
}

/* Черга Storage повна раніше, ніж він отримав процесор: запис не прийнято, без Q_onError */
static void test_full_queue_is_rejected_with_counter(void)
{
    storage_stats_t s;
    unsigned accepted = 0U;

    for (uint16_t i = 0U; i < 25U; i++)
    {
        accepted += store(SL_LOG_MOTION, i, 0U, i) ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT(21U - STORAGE_QUEUE_RESERVE, accepted);
    ao_host_ms(100U);
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(25U, s.stored + s.dropped);
    TEST_ASSERT_EQUAL_UINT(accepted, lock.n);
}

static void test_record_is_stored_and_reported(void)
{
    flash_log_t after;

    fake_platform_advance_ms(1234U);
    (void)store(SL_LOG_MOTION, 7U, 0U, 55U);
    ao_host_ms(5U);

    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT16(55U, lock.got[0].store.tag);
    TEST_ASSERT_EQUAL_UINT32(1U, lock.got[0].store.seq);
    /* формат sl_journal.c без змін */
    TEST_ASSERT_EQUAL_STRING("EVT,id=1,t_ms=1234,name=MOTION,arg=7,flash=ok\r\n", fake_console_text);

    remount(&after);
    TEST_ASSERT_EQUAL_UINT32(2U, after.next_seq);
    TEST_ASSERT_EQUAL_UINT32(1U, flash_log_valid_count(&after));
}

static void test_photo_keeps_reference(void)
{
    flash_log_iter_t it;
    flash_log_entry_t e;
    flash_log_slot_t s;

    (void)store(SL_LOG_TAMPER, 0U, 0U, 1U);
    (void)store(SL_LOG_PHOTO, 42U, 1U, 2U);
    (void)store(SL_LOG_PHOTO_ERR, 3U, 1U, 3U);
    ao_host_ms(20U);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=2,t_ms=0,name=PHOTO,arg=42,ref=1,flash=ok\r\n"));

    flash_log_iter_begin(&jlog, &it);
    (void)flash_log_next(&jlog, &it, &e, &s, NULL);
    (void)flash_log_next(&jlog, &it, &e, &s, NULL);
    TEST_ASSERT_EQUAL_HEX8(FLASH_LOG_PHOTO_SAVED, e.type);
    TEST_ASSERT_EQUAL_UINT32(42U, e.frame_id);
    TEST_ASSERT_EQUAL_UINT32(1U, e.arg);
    (void)flash_log_next(&jlog, &it, &e, &s, NULL);
    TEST_ASSERT_EQUAL_HEX8(FLASH_LOG_PHOTO_FAILED, e.type);
    TEST_ASSERT_EQUAL_UINT32(3U, e.arg2);
}

/* Пачка під час запису відкладається і записується в тому самому порядку */
static void test_burst_is_deferred_in_order(void)
{
    storage_stats_t s;

    for (uint16_t i = 0U; i < 12U; i++)
    {
        (void)store(SL_LOG_MOTION, i, 0U, i);
    }
    ao_host_ms(60U);
    TEST_ASSERT_EQUAL_UINT(12U, lock.n);
    for (unsigned i = 0U; i < 12U; i++)
    {
        TEST_ASSERT_EQUAL_UINT16(i, lock.got[i].store.tag);
        TEST_ASSERT_EQUAL_UINT32(i + 1U, lock.got[i].store.seq);
    }
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(12U, s.stored);
    TEST_ASSERT_EQUAL_UINT32(11U, s.deferred);
    TEST_ASSERT_EQUAL_UINT32(0U, s.dropped);
    TEST_ASSERT_EQUAL_UINT(12U, count_lines("EVT,id="));
}

/* Відкладених забагато: звичайні відкидаються з відповіддю, місце для PHOTO лишається */
static void test_overflow_replies_and_keeps_photo_reserve(void)
{
    storage_stats_t s;
    unsigned lost = 0U;

    (void)store(SL_LOG_MOTION, 0U, 0U, 100U);
    (void)ao_host_run();   /* перший запис уже в роботі */
    for (uint16_t i = 0U; i < 16U; i++)
    {
        (void)store(SL_LOG_MOTION, i, 0U, i);
        (void)ao_host_run();
    }
    (void)store(SL_LOG_PHOTO, 1U, 1U, 200U);
    ao_host_ms(100U);

    TEST_ASSERT_EQUAL_UINT(18U, lock.n);
    for (unsigned i = 0U; i < lock.n; i++)
    {
        lost += (lock.got[i].store.seq == SL_LOG_ID_NONE) ? 1U : 0U;
    }
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT(2U, lost);
    TEST_ASSERT_EQUAL_UINT32(2U, s.dropped);
    /* відкинуті номера не витратили: ID у Flash без пропусків */
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=16,t_ms=0,name=PHOTO,arg=1,ref=1,flash=ok"));
}

/* Межа сектора: стирання 64 мс AO чекає у стані polling, решта AO працюють */
static void test_sector_erase_does_not_block(void)
{
    uint32_t t0;

    jlog.head = FLASH_LOG_PER_SECTOR;
    jlog.head_needs_erase = true;
    jlog.valid[1] = 5U;
    fake_w25q64_mem()[FLASH_LOG_BASE + W25Q64_SECTOR_SIZE] = 0x00U;

    t0 = Platform_Millis();
    (void)store(SL_LOG_LOCKED, 0U, 0U, 1U);
    ao_host_ms(30U);
    TEST_ASSERT_FALSE(fake_console_has("EVT,id=1,"));
    ao_host_ms(60U);
    TEST_ASSERT_TRUE(fake_console_has("name=LOCKED,arg=0,flash=ok\r\n"));
    TEST_ASSERT_UINT32_WITHIN(30U, t0 + 70U, Platform_Millis());
    TEST_ASSERT_EQUAL_UINT8(1U, jlog.valid[1]);
}

/* Повільний UART: рядки не губляться, запис чекає своєї черги */
static void test_slow_console_loses_nothing(void)
{
    fake_console_hold = true;
    for (uint16_t i = 0U; i < 14U; i++)
    {
        (void)store(SL_LOG_MOTION, i, 0U, i);
    }
    for (unsigned i = 0U; i < 4U; i++)   /* пул рядків зайняли інші AO */
    {
        (void)AoLog("# busy %u\r\n", i);
    }
    ao_host_ms(200U);
    TEST_ASSERT_EQUAL_UINT(0U, fake_console_len);
    fake_console_release();
    ao_host_ms(200U);
    TEST_ASSERT_EQUAL_UINT(14U, count_lines("EVT,id="));
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=14,"));
}

/* qp-design.md §4.4: номер тривоги потрібен одразу — навіть коли Storage стирає сектор */
static void test_log_id_does_not_wait_for_flash(void)
{
    jlog.head = FLASH_LOG_PER_SECTOR;
    jlog.head_needs_erase = true;

    (void)store(SL_LOG_LOCKED, 0U, 0U, 1U);
    ao_host_ms(5U);                        /* іде стирання */
    (void)store(SL_LOG_MOTION, 0U, 0U, 2U);
    (void)store(SL_LOG_TAMPER, 0U, 0U, 3U);
    (void)ao_host_run();                   /* жодного тіку */
    TEST_ASSERT_EQUAL_UINT(3U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(2U, lock.got[1].store.seq);
    TEST_ASSERT_EQUAL_UINT16(3U, lock.got[2].store.tag);
    TEST_ASSERT_EQUAL_UINT32(3U, lock.got[2].store.seq);
    TEST_ASSERT_EQUAL_UINT(0U, fake_console_len);
    ao_host_ms(80U);
    TEST_ASSERT_EQUAL_UINT(3U, count_lines("flash=ok"));
}

/* Тестові записи команди e і події під час неї не ділять номерів */
static void test_events_during_bench_keep_order(void)
{
    flash_log_t after;

    command(JOURNAL_BENCH);
    ao_host_ms(20U);
    (void)store(SL_LOG_MOTION, 0U, 0U, 1U);
    ao_host_ms(1000U);
    TEST_ASSERT_EQUAL_UINT32(101U, lock.got[0].store.seq);
    TEST_ASSERT_TRUE(fake_console_has("FLOG,readback=PASS,match=100,of=100\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=101,"));
    TEST_ASSERT_EQUAL_UINT(0U, count_lines("flash=err"));
    remount(&after);
    TEST_ASSERT_EQUAL_UINT32(102U, after.next_seq);
}

static void test_unknown_type_gets_no_id(void)
{
    storage_stats_t s;

    (void)store(SL_LOG_NONE, 0U, 0U, 1U);
    (void)store(SL_LOG_COUNT, 0U, 0U, 2U);
    (void)store(SL_LOG_TEST, 7U, 0U, 3U);
    ao_host_ms(10U);
    TEST_ASSERT_EQUAL_UINT32(SL_LOG_ID_NONE, lock.got[0].store.seq);
    TEST_ASSERT_EQUAL_UINT32(SL_LOG_ID_NONE, lock.got[1].store.seq);
    TEST_ASSERT_EQUAL_UINT32(1U, lock.got[2].store.seq);
    TEST_ASSERT_TRUE(fake_console_has("name=TEST,arg=7,flash=ok"));
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.last_id);
    TEST_ASSERT_EQUAL_UINT32(0U, s.pending);
}

static void test_dump_format_and_summary(void)
{
    (void)store(SL_LOG_LOCKED, 15000U, 0U, 1U);
    (void)store(SL_LOG_WRONG_CODE, 2U, 0U, 2U);
    ao_host_ms(20U);
    fake_console_clear();

    command(JOURNAL_DUMP);
    ao_host_ms(50U);
    TEST_ASSERT_EQUAL_STRING(
        "LOG,seq=1,boot=1,t_ms=0,type=LOCKED,arg=15000,arg2=0,frame=none,crc=ok\r\n"
        "LOG,seq=2,boot=1,t_ms=0,type=WRONG_CODE,arg=2,arg2=0,frame=none,crc=ok\r\n"
        "LOG,SUMMARY,valid=2,damaged=0,empty=1918,first_seq=1,last_seq=2,order=ok,boot=1\r\n",
        fake_console_text);
}

/* Подія під час довгого виводу записується одразу, вивід продовжується без повторів */
static void test_new_record_interrupts_dump(void)
{
    command(JOURNAL_BENCH);
    ao_host_ms(800U);
    fake_console_clear();
    lock.n = 0U;

    fake_console_hold = true;
    command(JOURNAL_DUMP);
    ao_host_ms(5U);                       /* вивід став: пул рядків скінчився */
    (void)store(SL_LOG_TAMPER, 9U, 0U, 1U);
    fake_console_release();
    ao_host_ms(5U);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(101U, lock.got[0].store.seq);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=101,"));

    ao_host_ms(800U);
    TEST_ASSERT_EQUAL_UINT(100U, count_lines("LOG,seq="));
    TEST_ASSERT_EQUAL_UINT(1U, count_lines("LOG,SUMMARY"));
    TEST_ASSERT_TRUE(fake_console_has("valid=100,damaged=0,empty=1820,first_seq=1,last_seq=100,order=ok"));
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=101,"));
}

/* FR-08: 100 подій, перезапуск, усі на місці в правильному порядку */
static void test_bench_100_events_survive_restart(void)
{
    flash_log_t after;

    command(JOURNAL_BENCH);
    ao_host_ms(1000U);
    TEST_ASSERT_TRUE(fake_console_has("FLOG,test=100,ok=100,first_seq=1,last_seq=100,erases=0,"));
    TEST_ASSERT_TRUE(fake_console_has("FLOG,readback=PASS,match=100,of=100\r\n"));
    remount(&after);
    TEST_ASSERT_EQUAL_UINT32(100U, flash_log_valid_count(&after));
    TEST_ASSERT_EQUAL_UINT32(101U, after.next_seq);
}

static void test_corrupt_marks_last_record(void)
{
    command(JOURNAL_CORRUPT);
    ao_host_ms(10U);
    TEST_ASSERT_TRUE(fake_console_has("FLOG,corrupt=SKIP,"));

    (void)store(SL_LOG_LOCKED, 0U, 0U, 1U);
    ao_host_ms(10U);
    command(JOURNAL_CORRUPT);
    command(JOURNAL_DUMP);
    ao_host_ms(50U);
    TEST_ASSERT_TRUE(fake_console_has("FLOG,corrupt=DONE,addr=0x001000,seq=1\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("LOG,addr=0x001000,crc=bad\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("valid=0,damaged=1,"));
}

static void test_log_erase(void)
{
    flash_log_t after;

    (void)store(SL_LOG_LOCKED, 0U, 0U, 1U);
    ao_host_ms(10U);
    command(JOURNAL_ERASE);
    ao_host_ms(5U);
    (void)store(SL_LOG_MOTION, 0U, 0U, 2U);    /* під час стирання — відкладається */
    ao_host_ms(16U * 70U);
    TEST_ASSERT_TRUE(fake_console_has("FLOG,format=PASS,us="));
    TEST_ASSERT_EQUAL_UINT(2U, lock.n);
    /* нумерація не повертається назад: посилання кадр → подія лишаються однозначними */
    TEST_ASSERT_EQUAL_UINT32(2U, lock.got[1].store.seq);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=2,t_ms=15,name=MOTION,arg=0,flash=ok\r\n"));
    remount(&after);
    TEST_ASSERT_EQUAL_UINT32(1U, flash_log_valid_count(&after));
}

/* Без Flash журнал лише друкується, як flash=err у ЛР4 */
static void test_off_without_flash(void)
{
    storage_stats_t s;

    start(false);
    (void)store(SL_LOG_MOTION, 0U, 0U, 1U);
    command(JOURNAL_DUMP);
    ao_host_ms(5U);
    TEST_ASSERT_EQUAL_UINT32(1U, lock.got[0].store.seq);   /* номер є, запис лише друкується */
    TEST_ASSERT_TRUE(fake_console_has("name=MOTION,arg=0,flash=err\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("FLOG,cmd=d,err=state\r\n"));
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.unsaved);

    command(JOURNAL_ERASE);              /* вихід зі стану off */
    ao_host_ms(1200U);
    (void)store(SL_LOG_MOTION, 0U, 0U, 2U);
    ao_host_ms(10U);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=2,t_ms=1205,name=MOTION,arg=0,flash=ok\r\n"));
}

/* Мікросхема зникла: помилки, після трьох невдалих стирань — off, ніхто не чекає вічно */
static void test_dead_flash_turns_journal_off(void)
{
    jlog.head_needs_erase = true;
    busy_flash_absent = true;
    for (uint16_t i = 0U; i < 5U; i++)
    {
        (void)store(SL_LOG_MOTION, i, 0U, i);
        ao_host_ms(3U);
    }
    TEST_ASSERT_EQUAL_UINT(5U, lock.n);
    TEST_ASSERT_EQUAL_UINT(3U, count_lines("LOG,ERR,op=erase,err="));
    TEST_ASSERT_EQUAL_UINT(1U, count_lines("LOG,ERR,op=disable\r\n"));
    TEST_ASSERT_EQUAL_UINT(5U, count_lines("flash=err"));
}

static void test_failed_write_is_reported(void)
{
    /* перші 4 обміни — статус BUSY і 06h, далі збій SPI */
    fake_w25q64_fail_from(4U, 1U, DEV_ERR_BUS);
    (void)store(SL_LOG_MOTION, 0U, 0U, 1U);
    ao_host_ms(10U);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=1,t_ms=0,name=MOTION,arg=0,flash=err\r\n"));
    TEST_ASSERT_TRUE(fake_console_has("LOG,ERR,op=append,seq=1,err="));
    (void)store(SL_LOG_MOTION, 0U, 0U, 2U);
    ao_host_ms(10U);
    TEST_ASSERT_TRUE(fake_console_has("EVT,id=2,t_ms=10,name=MOTION,arg=0,flash=ok\r\n"));
}

static void capture_window(bool open)
{
    static QEvt const open_evt = QEVT_INITIALIZER(CAPTURE_WIN_OPEN_SIG);
    static QEvt const close_evt = QEVT_INITIALIZER(CAPTURE_WIN_CLOSE_SIG);

    /* Як на платі: прапорець — синхронно (камера після VSYNC), подія — потім */
    if (open)
    {
        CaptureGate_Begin();
    }
    else
    {
        CaptureGate_End();
    }
    QACTIVE_PUBLISH(open ? &open_evt : &close_evt, NULL);
}

/* Вікно зйомки: номер видається одразу, а до Flash — жодного запиту до кінця вікна */
static void test_capture_window_holds_flash_traffic(void)
{
    flash_stats_t f0;
    flash_stats_t f1;
    storage_stats_t s;

    capture_window(true);
    (void)ao_host_run();
    Flash_stats(&f0);
    (void)store(SL_LOG_MOTION, 1U, 0U, 1U);
    ao_host_ms(200U);

    Flash_stats(&f1);
    TEST_ASSERT_EQUAL_UINT32(f0.requests, f1.requests);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);
    TEST_ASSERT_EQUAL_UINT32(1U, lock.got[0].store.seq);
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(0U, s.stored);
    TEST_ASSERT_EQUAL_UINT32(1U, s.capture_held);

    capture_window(false);
    ao_host_ms(20U);
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.stored);
    TEST_ASSERT_EQUAL_UINT32(0U, s.unsaved);
}

/* Вікно відкрилось, поки Flash зайнята: за все вікно — жодного опитування BUSY */
static void test_capture_window_stops_busy_polling(void)
{
    flash_stats_t f0;
    flash_stats_t f1;
    storage_stats_t s;

    busy_flash_program_ms = 300U;
    (void)store(SL_LOG_MOTION, 1U, 0U, 1U);
    ao_host_ms(5U);
    capture_window(true);
    (void)ao_host_run();
    Flash_stats(&f0);
    ao_host_ms(1000U);   /* вікно ≈ 1,0–1,2 с */
    Flash_stats(&f1);
    TEST_ASSERT_EQUAL_UINT32(f0.requests, f1.requests);   /* і вже надісланий не виконано */

    capture_window(false);
    ao_host_ms(20U);
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.stored);
    TEST_ASSERT_EQUAL_UINT32(0U, s.unsaved);
}

/* Плата, H03 п. 4: прапорець вікна піднято, а подія OPEN ще стоїть у черзі Storage за іншими
 * (Storage нижча за пріоритетом). Storage про вікно ще не знає і шле FLASH_REQ — Flash сама не
 * чіпає SPI до кінця вікна */
static void test_flash_holds_request_before_storage_sees_window(void)
{
    flash_stats_t f0;
    flash_stats_t f1;
    storage_stats_t s;

    Flash_stats(&f0);
    CaptureGate_Begin();   /* без публікації OPEN */
    (void)store(SL_LOG_MOTION, 1U, 0U, 1U);
    ao_host_ms(300U);

    Flash_stats(&f1);
    TEST_ASSERT_EQUAL_UINT32(f0.requests, f1.requests);
    TEST_ASSERT_EQUAL_UINT32(f0.capture_held + 1U, f1.capture_held);
    TEST_ASSERT_EQUAL_UINT(1U, lock.n);   /* номер видано одразу */
    TEST_ASSERT_EQUAL_INT(0, ao_host_preempt_depth);

    capture_window(false);
    ao_host_ms(20U);
    Storage_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.stored);
    TEST_ASSERT_EQUAL_UINT32(0U, s.unsaved);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_is_stored_and_reported);
    RUN_TEST(test_full_queue_is_rejected_with_counter);
    RUN_TEST(test_photo_keeps_reference);
    RUN_TEST(test_burst_is_deferred_in_order);
    RUN_TEST(test_overflow_replies_and_keeps_photo_reserve);
    RUN_TEST(test_sector_erase_does_not_block);
    RUN_TEST(test_slow_console_loses_nothing);
    RUN_TEST(test_log_id_does_not_wait_for_flash);
    RUN_TEST(test_events_during_bench_keep_order);
    RUN_TEST(test_unknown_type_gets_no_id);
    RUN_TEST(test_dump_format_and_summary);
    RUN_TEST(test_new_record_interrupts_dump);
    RUN_TEST(test_bench_100_events_survive_restart);
    RUN_TEST(test_corrupt_marks_last_record);
    RUN_TEST(test_log_erase);
    RUN_TEST(test_off_without_flash);
    RUN_TEST(test_dead_flash_turns_journal_off);
    RUN_TEST(test_failed_write_is_reported);
    RUN_TEST(test_capture_window_holds_flash_traffic);
    RUN_TEST(test_capture_window_stops_busy_polling);
    RUN_TEST(test_flash_holds_request_before_storage_sees_window);
    return UNITY_END();
}
