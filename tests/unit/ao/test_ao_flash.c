/**
  * @file    test_ao_flash.c
  * @brief   ЛР5: AO Flash, flash_client і кадр по кроках (frame_io) без плати.
  */
#include <string.h>

#include "unity.h"

#include "ao_client.h"
#include "ao_flash.h"
#include "busy_flash.h"
#include "capture_gate.h"
#include "fake_console.h"
#include "fake_delay.h"
#include "fake_platform.h"
#include "fake_w25q64.h"
#include "frame_io.h"
#include "ao_host.h"

/* Мінімальний клієнт із двома станами — так само влаштовані Storage і Camera */
typedef struct
{
    QActive        super;
    QTimeEvt       poll;
    flash_client_t flash;
    frame_io_t     io;
    bool           done;
    dev_status_t   result;
    unsigned       polls;
} FrameAo;

static FrameAo     cam;
static ao_client_t other;
static w25q64_t    dev;
static uint8_t     frame[38400];
static uint8_t     loaded[38400];

enum { START_SIG = MAX_SIG };
static QEvt const start_evt = QEVT_INITIALIZER(START_SIG);

static QState FrameAo_polling(FrameAo *me, QEvt const *e);

static QState FrameAo_work(FrameAo *me, QEvt const *e)
{
    dev_status_t st = DEV_OK;

    switch (e->sig)
    {
        case START_SIG:
            me->done = !FrameIo_next(&me->io, &me->flash, DEV_OK, &me->result);
            return Q_HANDLED();
        case FLASH_DONE_SIG:
            switch (FlashClient_done(&me->flash, Q_EVT_CAST(FlashDoneEvt), &st))
            {
                case FLASH_RES_BUSY:
                    return Q_TRAN(&FrameAo_polling);
                case FLASH_RES_DONE:
                    me->done = !FrameIo_next(&me->io, &me->flash, st, &me->result);
                    return Q_HANDLED();
                default:
                    return Q_HANDLED();
            }
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState FrameAo_polling(FrameAo *me, QEvt const *e)
{
    switch (e->sig)
    {
        case Q_ENTRY_SIG:
            me->polls++;
            QTimeEvt_armX(&me->poll, MS(TBD_FLASH_POLL_MS), 0U);
            return Q_HANDLED();
        case FLASH_POLL_SIG:
            FlashClient_retry(&me->flash);
            return Q_TRAN(&FrameAo_work);
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState FrameAo_initial(FrameAo *me, void const *par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&FrameAo_work);
}

void setUp(void)
{
    fake_platform_reset();
    fake_delay_reset();
    busy_flash_reset();
    TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_init(&dev, busy_flash_bus(), fake_delay_ms));

    while (App_CaptureActive())   /* вікно, лишене тестом, що впав */
    {
        CaptureGate_End();
    }
    ao_host_reset(16U, 8U);
    fake_console_start(1U, 16U);
    memset(&cam, 0, sizeof(cam));
    QActive_ctor(&cam.super, Q_STATE_CAST(&FrameAo_initial));
    QTimeEvt_ctorX(&cam.poll, &cam.super, FLASH_POLL_SIG, 0U);
    FlashClient_init(&cam.flash, &cam.super);
    ao_host_start(&cam.super, 2U, 4U);
    ao_client_start(&other, 3U, 8U);
    Flash_ctor(&dev);
    ao_host_start(AO_Flash, 8U, 4U);

    for (size_t i = 0U; i < sizeof(frame); i++)
    {
        frame[i] = (uint8_t)((i * 7U) ^ (i >> 8));
    }
    memset(loaded, 0, sizeof(loaded));
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, ao_host_events_in_use(), "витік подій");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, busy_flash_violations, "команда під час BUSY");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, fake_w25q64_protocol_errors(), "протокол SPI");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, fake_delay_calls, "AO чекав у затримці");
}

static void post(flash_op_t op, uint32_t addr, uint8_t *buf, uint16_t len, uint16_t tag)
{
    FlashReqEvt *r = Q_NEW(FlashReqEvt, FLASH_REQ_SIG);

    r->replyTo = &other.super;
    r->buf = buf;
    r->addr = addr;
    r->len = len;
    r->tag = tag;
    r->op = (uint8_t)op;
    QACTIVE_POST(AO_Flash, &r->super, NULL);
    (void)ao_host_run();
}

static void test_program_starts_then_busy_then_reads_back(void)
{
    uint8_t w[4] = { 1U, 2U, 3U, 4U };
    uint8_t r[4] = { 0U };

    post(FLASH_OP_PROGRAM, 0x100U, w, 4U, 1U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, other.got[0].flash.st);
    TEST_ASSERT_FALSE(other.got[0].flash.busy);

    post(FLASH_OP_READ, 0x100U, r, 4U, 2U);
    TEST_ASSERT_TRUE(other.got[1].flash.busy);
    TEST_ASSERT_EQUAL_UINT16(2U, other.got[1].flash.tag);
    TEST_ASSERT_EQUAL_HEX8(0U, r[0]);

    ao_host_ms(1U);
    post(FLASH_OP_READ, 0x100U, r, 4U, 3U);
    TEST_ASSERT_FALSE(other.got[2].flash.busy);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, r, 4U);
}

static void test_bad_request_is_not_a_fault(void)
{
    uint8_t b[4] = { 0U };
    flash_stats_t s;

    for (unsigned i = 0U; i < 5U; i++)
    {
        post(FLASH_OP_PROGRAM, 0xFFU, b, 4U, 0U);   /* через межу сторінки */
        TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, other.got[i].flash.st);
    }
    post(FLASH_OP_READ, 0U, b, 300U, 0U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, other.got[5].flash.st);
    Flash_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(0U, s.faults);
}

static void test_missing_chip_faults_and_recovers(void)
{
    uint8_t b[4] = { 0U };
    flash_stats_t s;

    busy_flash_absent = true;
    for (unsigned i = 0U; i < TBD_FLASH_FAILS_MAX; i++)
    {
        post(FLASH_OP_READ, 0U, b, 4U, 0U);
        TEST_ASSERT_EQUAL_INT(DEV_ERR_ID, other.got[i].flash.st);
        TEST_ASSERT_FALSE(other.got[i].flash.busy);
    }
    TEST_ASSERT_TRUE(fake_console_has("FLASH,state=fault,errors=3\r\n"));
    post(FLASH_OP_READ, 0U, b, 4U, 9U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, other.got[3].flash.st);

    ao_host_ms(2U * TBD_FLASH_RECOVER_MS);
    Flash_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.faults);
    TEST_ASSERT_FALSE(fake_console_has("state=serving"));

    busy_flash_absent = false;
    ao_host_ms(TBD_FLASH_RECOVER_MS);
    TEST_ASSERT_TRUE(fake_console_has("FLASH,state=serving,rejected=1\r\n"));
    post(FLASH_OP_READ, 0U, b, 4U, 10U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, other.got[4].flash.st);
}

static void run_until_done(uint32_t limit_ms)
{
    cam.done = false;
    QACTIVE_POST(&cam.super, &start_evt, NULL);
    (void)ao_host_run();
    while (!cam.done && (limit_ms-- > 0U))
    {
        ao_host_ms(1U);
    }
    TEST_ASSERT_TRUE_MESSAGE(cam.done, "кадр не завершено");
}

static void save_frame(uint32_t id)
{
    frame_header_t h = { 0 };

    h.format = FRAME_FORMAT_RGB565;
    h.width = 160U;
    h.height = 120U;
    h.event_seq = 17U;
    h.data_len = sizeof(frame);
    FrameIo_save(&cam.io, &h, id, frame);
    run_until_done(3000U);
}

/* Кадр, записаний кроками, читає блокувальний frame_store ЛР4 — формат той самий */
static void test_saved_frame_is_readable_by_frame_store(void)
{
    frame_store_t fs;
    frame_header_t h;

    save_frame(1U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, cam.result);
    TEST_ASSERT_EQUAL_UINT(10U, fake_w25q64_erase_count());
    TEST_ASSERT_EQUAL_UINT(151U, fake_w25q64_program_count());
    TEST_ASSERT_TRUE(cam.polls > 0U);

    ao_host_ms(5U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, frame_store_mount(&fs, &dev));
    TEST_ASSERT_EQUAL_UINT32(2U, fs.next_id);
    TEST_ASSERT_EQUAL_INT(DEV_OK, frame_store_read(&fs, 1U, &h, loaded, sizeof(loaded)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(frame, loaded, sizeof(frame));
    TEST_ASSERT_EQUAL_UINT32(17U, h.event_seq);
}

static void test_cam_load_reads_page_by_page(void)
{
    save_frame(1U);
    ao_host_ms(5U);
    fake_w25q64_set_max_transfer(W25Q64_PAGE_SIZE);   /* довший обмін — помилка */
    FrameIo_load(&cam.io, 1U, loaded, sizeof(loaded));
    run_until_done(100U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, cam.result);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(frame, loaded, sizeof(frame));
    TEST_ASSERT_EQUAL_UINT16(160U, cam.io.hdr.width);
}

static void test_load_errors(void)
{
    FrameIo_load(&cam.io, 5U, loaded, sizeof(loaded));
    run_until_done(10U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_ID, cam.result);

    FrameIo_load(&cam.io, 0U, loaded, sizeof(loaded));
    run_until_done(10U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, cam.result);

    save_frame(1U);
    ao_host_ms(5U);
    FrameIo_load(&cam.io, 1U, loaded, 100U);
    run_until_done(10U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, cam.result);

    fake_w25q64_mem()[FLASH_FRAME_BASE + FLASH_FRAME_DATA_OFFSET + 1000U] ^= 0x01U;
    FrameIo_load(&cam.io, 1U, loaded, sizeof(loaded));
    run_until_done(100U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_STATE, cam.result);
}

static void test_save_rejects_bad_size(void)
{
    frame_header_t h = { 0 };

    FrameIo_save(&cam.io, &h, 1U, frame);
    run_until_done(10U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, cam.result);
}

/* Обрив живлення посеред кадру: без заголовка кадру немає */
static void test_power_cut_leaves_no_frame(void)
{
    frame_store_t fs;
    frame_header_t h;

    fake_w25q64_cut_after(10U * 4096U + 20000U);
    save_frame(1U);
    TEST_ASSERT_NOT_EQUAL(DEV_OK, cam.result);
    fake_w25q64_power_on();
    ao_host_ms(100U);
    TEST_ASSERT_EQUAL_INT(DEV_OK, frame_store_mount(&fs, &dev));
    TEST_ASSERT_EQUAL_INT(DEV_ERR_ID, frame_store_read_header(&fs, 1U, &h));
}

/* Стирання, що не закінчується: клієнт здається після ліміту, а не чекає вічно */
static void test_endless_busy_times_out(void)
{
    busy_flash_erase_ms = 1000000U;
    frame_header_t h = { 0 };

    h.data_len = 256U;
    FrameIo_save(&cam.io, &h, 1U, frame);
    run_until_done(FLASH_BUSY_LIMIT_MS + 5U);
    TEST_ASSERT_EQUAL_INT(DEV_ERR_TIMEOUT, cam.result);
}

static void test_stale_reply_is_ignored(void)
{
    flash_client_t c;
    FlashDoneEvt d = { QEVT_INITIALIZER(FLASH_DONE_SIG), 3U, false, DEV_OK };
    dev_status_t st = DEV_ERR_BUS;

    FlashClient_init(&c, &cam.super);
    c.tag = 4U;
    TEST_ASSERT_EQUAL_INT(FLASH_RES_STALE, FlashClient_done(&c, &d, &st));
    TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, st);
}

static void close_window(void)
{
    static QEvt const close_evt = QEVT_INITIALIZER(CAPTURE_WIN_CLOSE_SIG);

    CaptureGate_End();
    QACTIVE_PUBLISH(&close_evt, NULL);
    (void)ao_host_run();
}

/* H03 п. 4 (short_frame): у вікні зйомки Flash не чіпає SPI для жодного клієнта — і для запиту,
 * що вже стояв у її черзі до відкриття вікна. Після CLOSE усі виконуються, відповіді правильні */
static void test_capture_window_defers_every_client(void)
{
    uint8_t w[4] = { 5U, 6U, 7U, 8U };
    uint8_t r[4] = { 0U };
    FlashReqEvt *q = Q_NEW(FlashReqEvt, FLASH_REQ_SIG);
    flash_stats_t s;

    post(FLASH_OP_PROGRAM, 0x200U, w, 4U, 1U);
    ao_host_ms(1U);

    /* запит уже в черзі Flash, тоді камера відкриває вікно */
    q->replyTo = &other.super;
    q->buf = r;
    q->addr = 0x200U;
    q->len = 4U;
    q->tag = 2U;
    q->op = (uint8_t)FLASH_OP_READ;
    QACTIVE_POST(AO_Flash, &q->super, NULL);
    CaptureGate_Begin();
    (void)ao_host_run();
    FlashClient_request(&cam.flash, FLASH_OP_READ, 0x200U, loaded, 4U);   /* другий клієнт */
    ao_host_ms(500U);

    Flash_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(1U, s.requests);
    TEST_ASSERT_EQUAL_UINT32(2U, s.capture_held);
    TEST_ASSERT_EQUAL_size_t(1U, other.n);
    TEST_ASSERT_EQUAL_INT(0, ao_host_preempt_depth);

    close_window();
    TEST_ASSERT_EQUAL_size_t(2U, other.n);
    TEST_ASSERT_EQUAL_UINT16(2U, other.got[1].flash.tag);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, r, 4U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, loaded, 4U);
    Flash_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(3U, s.requests);
}

/* Вікна підряд: CLOSE першого дійшов, коли вже відкрилось друге — запит чекає далі */
static void test_back_to_back_windows_keep_request_held(void)
{
    uint8_t r[4] = { 0U };
    flash_stats_t s;

    CaptureGate_Begin();
    post(FLASH_OP_READ, 0U, r, 4U, 1U);
    CaptureGate_End();
    CaptureGate_Begin();   /* наступний кадр раніше, ніж Flash отримала CLOSE */
    {
        static QEvt const close_evt = QEVT_INITIALIZER(CAPTURE_WIN_CLOSE_SIG);
        QACTIVE_PUBLISH(&close_evt, NULL);
        (void)ao_host_run();
    }
    Flash_stats(&s);
    TEST_ASSERT_EQUAL_UINT32(0U, s.requests);
    TEST_ASSERT_EQUAL_size_t(0U, other.n);

    close_window();
    TEST_ASSERT_EQUAL_size_t(1U, other.n);
    TEST_ASSERT_EQUAL_INT(DEV_OK, other.got[0].flash.st);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_program_starts_then_busy_then_reads_back);
    RUN_TEST(test_bad_request_is_not_a_fault);
    RUN_TEST(test_missing_chip_faults_and_recovers);
    RUN_TEST(test_saved_frame_is_readable_by_frame_store);
    RUN_TEST(test_cam_load_reads_page_by_page);
    RUN_TEST(test_load_errors);
    RUN_TEST(test_save_rejects_bad_size);
    RUN_TEST(test_power_cut_leaves_no_frame);
    RUN_TEST(test_endless_busy_times_out);
    RUN_TEST(test_stale_reply_is_ignored);
    RUN_TEST(test_capture_window_defers_every_client);
    RUN_TEST(test_back_to_back_windows_keep_request_held);
    return UNITY_END();
}
