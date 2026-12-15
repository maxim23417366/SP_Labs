/**
  * @file    test_w25q64.c
  * @brief   W25Q64: JEDEC ID і послідовність команд до SPI flash, перевірена через mock.
  *
  *          Тут важливий не лише результат функції, а й кадри на шині:
  *          Write Enable (06h) має йти окремим кадром перед Page Program (02h)
  *          і Sector Erase (20h), а після запису драйвер має дочекатися BUSY = 0.
  */
#include <string.h>

#include "unity.h"
#include "fake_delay.h"
#include "mock_spi.h"
#include "w25q64.h"
#include "capture_vectors.h"

static w25q64_t dev;

/* Типові відповіді MISO. Перший байт кадру — під час передачі команди (не значущий). */
static const uint8_t miso_jedec[]    = { 0xFF, 0xEF, 0x40, 0x17 };
static const uint8_t miso_sr_wel[]   = { 0xFF, W25Q64_SR1_WEL };
static const uint8_t miso_sr_busy[]  = { 0xFF, W25Q64_SR1_WEL | W25Q64_SR1_BUSY };
static const uint8_t miso_sr_ready[] = { 0xFF, 0x00 };

static void assert_frame(size_t i, const uint8_t *expected, size_t len)
{
  const mock_spi_frame_t *f = mock_spi_frame(i);

  TEST_ASSERT_EQUAL_size_t(len, f->len);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, f->mosi, len);
}

/* Ініціалізація займає кадр 0; далі нумерація кадрів з 1 */
static void init_ok(void)
{
  mock_spi_set_miso(0U, miso_jedec, sizeof(miso_jedec));
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_init(&dev, mock_spi_bus(), fake_delay_ms));
}

void setUp(void)
{
  mock_spi_reset();
  fake_delay_reset();
}

void tearDown(void)
{
  /* Після будь-якої операції CS# піднятий і протокол не порушено */
  TEST_ASSERT_FALSE(mock_spi_cs_active());
  TEST_ASSERT_EQUAL_UINT(0U, mock_spi_protocol_errors());
}

static void test_init_reads_jedec_id(void)
{
  static const uint8_t cmd[] = { 0x9F, 0xFF, 0xFF, 0xFF };

  init_ok();

  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());
  assert_frame(0U, cmd, sizeof(cmd));
  TEST_ASSERT_EQUAL_HEX8(0xEF, dev.jedec_id[0]);
  TEST_ASSERT_EQUAL_HEX8(0x40, dev.jedec_id[1]);
  TEST_ASSERT_EQUAL_HEX8(0x17, dev.jedec_id[2]);
}

/* Вектор зі spi_w25q64_jedec.sr (команда j, 8.335 мс): один кадр CS#,
 * MOSI 9F FF FF FF, MISO FF EF 40 17; UART: SPI,jedec=EF4017,err=ok */
static void test_capture_jedec_frame(void)
{
  uint8_t id[3] = { 0U };

  mock_spi_set_miso(0U, cap_w25q64_jedec_miso, sizeof(cap_w25q64_jedec_miso));
  dev.bus      = mock_spi_bus();
  dev.delay_ms = fake_delay_ms;
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_read_jedec_id(&dev, id));

  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());
  assert_frame(0U, cap_w25q64_jedec_mosi, sizeof(cap_w25q64_jedec_mosi));
  TEST_ASSERT_EQUAL_HEX8_ARRAY(&cap_w25q64_jedec_miso[1], id, 3U);
}

static void test_init_no_chip_reads_ff(void)
{
  /* MISO без мікросхеми «висить» у 1: mock за замовчуванням віддає 0xFF */
  TEST_ASSERT_EQUAL(DEV_ERR_ID, w25q64_init(&dev, mock_spi_bus(), fake_delay_ms));
}

static void test_init_other_chip_rejected(void)
{
  static const uint8_t miso_w25q32[] = { 0xFF, 0xEF, 0x40, 0x16 };   /* W25Q32: 32 Мбіт */

  mock_spi_set_miso(0U, miso_w25q32, sizeof(miso_w25q32));
  TEST_ASSERT_EQUAL(DEV_ERR_ID, w25q64_init(&dev, mock_spi_bus(), fake_delay_ms));
}

static void test_init_spi_error_releases_cs(void)
{
  mock_spi_fail_in_frame(0U, DEV_ERR_TIMEOUT);

  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_init(&dev, mock_spi_bus(), fake_delay_ms));
  /* tearDown перевіряє, що CS# піднятий навіть після збою */
}

static void test_init_null_params(void)
{
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_init(&dev, NULL, fake_delay_ms));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_init(&dev, mock_spi_bus(), NULL));
  TEST_ASSERT_EQUAL_size_t(0U, mock_spi_frame_count());
}

static void test_write_page_command_sequence(void)
{
  static const uint8_t data[] = { 0xDE, 0xAD, 0xBE, 0xEF };
  static const uint8_t wren[] = { 0x06 };
  static const uint8_t rdsr[] = { 0x05, 0xFF };
  static const uint8_t pp[]   = { 0x02, 0x12, 0x34, 0x00, 0xDE, 0xAD, 0xBE, 0xEF };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));      /* WEL після 06h */
  mock_spi_set_miso(4U, miso_sr_busy, sizeof(miso_sr_busy));    /* іде програмування */
  mock_spi_set_miso(5U, miso_sr_ready, sizeof(miso_sr_ready));  /* готово */

  TEST_ASSERT_EQUAL(DEV_OK, w25q64_write_page(&dev, 0x123400UL, data, sizeof(data)));

  TEST_ASSERT_EQUAL_size_t(6U, mock_spi_frame_count());
  assert_frame(1U, wren, sizeof(wren));   /* Write Enable — окремим кадром */
  assert_frame(2U, rdsr, sizeof(rdsr));   /* перевірка WEL */
  assert_frame(3U, pp, sizeof(pp));       /* команда + 24-біт адреса + дані */
  assert_frame(4U, rdsr, sizeof(rdsr));   /* BUSY = 1 */
  assert_frame(5U, rdsr, sizeof(rdsr));   /* BUSY = 0 */
  TEST_ASSERT_EQUAL_UINT32(1U, fake_delay_total_ms);
}

static void test_write_page_without_wel_is_not_programmed(void)
{
  static const uint8_t data[] = { 0x55 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_ready, sizeof(miso_sr_ready));  /* WEL = 0 (/WP активний) */

  TEST_ASSERT_EQUAL(DEV_ERR_STATE, w25q64_write_page(&dev, 0U, data, sizeof(data)));
  /* 02h так і не відправлено */
  TEST_ASSERT_EQUAL_size_t(3U, mock_spi_frame_count());
}

static void test_write_page_busy_timeout(void)
{
  static const uint8_t data[] = { 0x55 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  for (size_t f = 4U; f < MOCK_SPI_MAX_FRAMES; f++)
  {
    mock_spi_set_miso(f, miso_sr_busy, sizeof(miso_sr_busy));   /* BUSY не знімається */
  }

  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_write_page(&dev, 0U, data, sizeof(data)));
  /* tPP max = 3 мс: опитування на 0, 1, 2, 3 мс */
  TEST_ASSERT_EQUAL_UINT32(W25Q64_PROGRAM_TIMEOUT_MS, fake_delay_total_ms);
  TEST_ASSERT_EQUAL_size_t(4U + W25Q64_PROGRAM_TIMEOUT_MS + 1U, mock_spi_frame_count());
}

static void test_write_page_rejects_page_crossing(void)
{
  static uint8_t data[W25Q64_PAGE_SIZE + 1U];

  init_ok();

  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_write_page(&dev, 0x0000F0UL, data, 0x20U));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_write_page(&dev, 0U, data, sizeof(data)));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_write_page(&dev, 0U, data, 0U));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_write_page(&dev, W25Q64_SIZE_BYTES, data, 1U));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_write_page(&dev, 0U, NULL, 1U));
  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());   /* лише кадр init */
}

static void test_write_page_full_page_allowed(void)
{
  static uint8_t data[W25Q64_PAGE_SIZE];

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_set_miso(4U, miso_sr_ready, sizeof(miso_sr_ready));

  TEST_ASSERT_EQUAL(DEV_OK, w25q64_write_page(&dev, 0x000100UL, data, sizeof(data)));
  TEST_ASSERT_EQUAL_size_t(4U + W25Q64_PAGE_SIZE, mock_spi_frame(3U)->len);
}

static void test_write_page_spi_error_during_program(void)
{
  static const uint8_t data[] = { 0x55 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_fail_in_frame(3U, DEV_ERR_BUS);

  TEST_ASSERT_EQUAL(DEV_ERR_BUS, w25q64_write_page(&dev, 0U, data, sizeof(data)));
}

static void test_write_page_spi_error_while_polling_busy(void)
{
  static const uint8_t data[] = { 0x55 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_set_miso(4U, miso_sr_busy, sizeof(miso_sr_busy));
  mock_spi_fail_in_frame(5U, DEV_ERR_TIMEOUT);   /* друге читання 05h не вдалося */

  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_write_page(&dev, 0U, data, sizeof(data)));
  TEST_ASSERT_EQUAL_size_t(6U, mock_spi_frame_count());
}

static void test_read_data_returns_miso_bytes(void)
{
  static const uint8_t cmd[]  = { 0x03, 0x7F, 0xFF, 0xFC, 0xFF, 0xFF, 0xFF, 0xFF };
  static const uint8_t miso[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xDE, 0xAD, 0xBE, 0xEF };
  uint8_t buf[4] = { 0 };

  init_ok();
  mock_spi_set_miso(1U, miso, sizeof(miso));

  /* Останні 4 байти флешки: адреса 0x7FFFFC */
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_read(&dev, W25Q64_SIZE_BYTES - 4U, buf, sizeof(buf)));
  assert_frame(1U, cmd, sizeof(cmd));
  TEST_ASSERT_EQUAL_HEX8_ARRAY(&miso[4], buf, sizeof(buf));
}

static void test_read_rejects_out_of_range(void)
{
  uint8_t buf[8];

  init_ok();

  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_read(&dev, W25Q64_SIZE_BYTES - 4U, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_read(&dev, W25Q64_SIZE_BYTES, buf, 1U));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_read(&dev, 0U, NULL, 1U));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_read(&dev, 0U, buf, 0U));
  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());
}

static void test_erase_sector_busy_timeout(void)
{
  static const uint8_t wren[] = { 0x06 };
  static const uint8_t se[]   = { 0x20, 0x00, 0x30, 0x00 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  for (size_t f = 4U; f < MOCK_SPI_MAX_FRAMES; f++)
  {
    mock_spi_set_miso(f, miso_sr_busy, sizeof(miso_sr_busy));   /* BUSY не знімається */
  }

  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_erase_sector(&dev, 0x003000UL));
  assert_frame(1U, wren, sizeof(wren));
  assert_frame(3U, se, sizeof(se));
  /* tSE max = 400 мс: 401 опитування з кроком 1 мс */
  TEST_ASSERT_EQUAL_UINT32(W25Q64_ERASE_TIMEOUT_MS, fake_delay_total_ms);
  TEST_ASSERT_EQUAL_size_t(4U + W25Q64_ERASE_TIMEOUT_MS + 1U, mock_spi_frame_count());
}

static void test_erase_sector_completes(void)
{
  static const uint8_t se[] = { 0x20, 0x7F, 0xF0, 0x00 };

  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_set_miso(4U, miso_sr_busy, sizeof(miso_sr_busy));
  mock_spi_set_miso(5U, miso_sr_busy, sizeof(miso_sr_busy));
  mock_spi_set_miso(6U, miso_sr_ready, sizeof(miso_sr_ready));

  TEST_ASSERT_EQUAL(DEV_OK, w25q64_erase_sector(&dev, W25Q64_SIZE_BYTES - W25Q64_SECTOR_SIZE));
  assert_frame(3U, se, sizeof(se));
  TEST_ASSERT_EQUAL_size_t(7U, mock_spi_frame_count());
  TEST_ASSERT_EQUAL_UINT32(2U, fake_delay_total_ms);
}

static void test_erase_sector_spi_error_on_command(void)
{
  init_ok();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_fail_in_frame(3U, DEV_ERR_BUS);

  TEST_ASSERT_EQUAL(DEV_ERR_BUS, w25q64_erase_sector(&dev, 0U));
  /* Після збою команди 20h стан BUSY не опитується */
  TEST_ASSERT_EQUAL_size_t(4U, mock_spi_frame_count());
}

static void test_erase_sector_rejects_unaligned(void)
{
  init_ok();

  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_erase_sector(&dev, 0x001001UL));
  TEST_ASSERT_EQUAL(DEV_ERR_PARAM, w25q64_erase_sector(&dev, W25Q64_SIZE_BYTES));
  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());
}

static void test_erase_sector_without_wel(void)
{
  init_ok();
  mock_spi_set_miso(2U, miso_sr_ready, sizeof(miso_sr_ready));

  TEST_ASSERT_EQUAL(DEV_ERR_STATE, w25q64_erase_sector(&dev, 0U));
  TEST_ASSERT_EQUAL_size_t(3U, mock_spi_frame_count());
}

/* ---- ЛР4 (H02): шина під м'ютексом на всю операцію ------------------------ */

static void init_locked(void)
{
  mock_spi_set_miso(0U, miso_jedec, sizeof(miso_jedec));
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_init(&dev, mock_spi_bus_locked(), fake_delay_ms));
}

static void test_lock_wraps_whole_write_page(void)
{
  static const uint8_t data[] = { 0x01, 0x02 };

  init_locked();
  mock_spi_set_miso(2U, miso_sr_wel, sizeof(miso_sr_wel));
  mock_spi_set_miso(4U, miso_sr_busy, sizeof(miso_sr_busy));
  mock_spi_set_miso(5U, miso_sr_ready, sizeof(miso_sr_ready));

  TEST_ASSERT_EQUAL(DEV_OK, w25q64_write_page(&dev, 0x000100UL, data, sizeof(data)));

  /* init + write_page: по одному lock() на операцію, хоча кадрів у запису п'ять */
  TEST_ASSERT_EQUAL_size_t(6U, mock_spi_frame_count());
  TEST_ASSERT_EQUAL_UINT(2U, mock_spi_lock_calls());
  TEST_ASSERT_EQUAL_UINT(2U, mock_spi_unlock_calls());
  TEST_ASSERT_FALSE(mock_spi_lock_held());
  TEST_ASSERT_EQUAL_UINT(0U, mock_spi_protocol_errors());   /* жодного кадру поза lock() */
}

static void test_lock_released_after_error(void)
{
  static const uint8_t data[] = { 0x01 };

  init_locked();
  mock_spi_set_miso(2U, miso_sr_ready, sizeof(miso_sr_ready));   /* WEL = 0 */

  TEST_ASSERT_EQUAL(DEV_ERR_STATE, w25q64_write_page(&dev, 0U, data, sizeof(data)));
  TEST_ASSERT_FALSE(mock_spi_lock_held());
  TEST_ASSERT_EQUAL_UINT(mock_spi_lock_calls(), mock_spi_unlock_calls());
  TEST_ASSERT_EQUAL_UINT(0U, mock_spi_protocol_errors());
}

static void test_lock_timeout_sends_nothing(void)
{
  uint8_t buf[4];

  init_locked();
  mock_spi_lock_result(DEV_ERR_TIMEOUT);   /* шину тримає інша задача */

  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_read(&dev, 0U, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL(DEV_ERR_TIMEOUT, w25q64_erase_sector(&dev, 0U));
  TEST_ASSERT_EQUAL_size_t(1U, mock_spi_frame_count());   /* лише кадр init */
  TEST_ASSERT_EQUAL_UINT(1U, mock_spi_unlock_calls());     /* unlock() лише після init */
}

static void test_lock_wraps_read_and_status(void)
{
  uint8_t buf[2];
  uint8_t sr1 = 0U;

  init_locked();
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_read(&dev, 0U, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL(DEV_OK, w25q64_read_status(&dev, &sr1));
  TEST_ASSERT_EQUAL_UINT(3U, mock_spi_lock_calls());
  TEST_ASSERT_EQUAL_UINT(3U, mock_spi_unlock_calls());
  TEST_ASSERT_EQUAL_UINT(0U, mock_spi_protocol_errors());
}

/* ---- ЛР5 (H03): обміни через власника (exec) --------------------------------------- */

static struct
{
  unsigned     calls;
  unsigned     busy_left;     /* стільки разів відповісти busy */
  dev_status_t st;
  w25q64_op_t  op[8];
  uint32_t     addr[8];
  size_t       len[8];
} ex;

static dev_status_t ex_exec(w25q64_op_t op, uint32_t addr, uint8_t *buf, size_t len, bool *busy)
{
  if (ex.calls < 8U)
  {
    ex.op[ex.calls] = op;
    ex.addr[ex.calls] = addr;
    ex.len[ex.calls] = len;
  }
  ex.calls++;
  *busy = (ex.busy_left > 0U);
  if (*busy)
  {
    ex.busy_left--;
    return DEV_OK;
  }
  if ((op == W25Q64_OP_READ) || (op == W25Q64_OP_JEDEC))
  {
    memset(buf, (int)(addr >> 8), len);
  }
  return ex.st;
}

static void ex_use(w25q64_t *d)
{
  memset(&ex, 0, sizeof(ex));
  memset(d, 0, sizeof(*d));
  d->delay_ms = fake_delay_ms;
  d->exec = ex_exec;          /* bus = NULL: звернення повз власника впало б одразу */
  fake_delay_reset();
}

static void test_exec_read_is_split_into_pages(void)
{
  w25q64_t d;
  uint8_t buf[600];

  ex_use(&d);
  TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_read(&d, 0x1000U, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_UINT(3U, ex.calls);
  TEST_ASSERT_EQUAL_HEX32(0x1200U, ex.addr[2]);
  TEST_ASSERT_EQUAL_size_t(88U, ex.len[2]);
  TEST_ASSERT_EQUAL_HEX8(0x10U, buf[0]);
  TEST_ASSERT_EQUAL_HEX8(0x12U, buf[599]);
}

static void test_exec_write_and_erase_wait_in_client(void)
{
  w25q64_t d;
  uint8_t page[4] = { 1U, 2U, 3U, 4U };

  ex_use(&d);
  ex.busy_left = 3U;          /* чуже стирання ще триває */
  TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_write_page(&d, 0x100U, page, sizeof(page)));
  TEST_ASSERT_EQUAL_UINT(5U, ex.calls);
  TEST_ASSERT_EQUAL_INT(W25Q64_OP_PROGRAM, ex.op[3]);
  TEST_ASSERT_EQUAL_INT(W25Q64_OP_STATUS, ex.op[4]);
  TEST_ASSERT_EQUAL_UINT32(3U, fake_delay_calls);

  ex_use(&d);
  TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_erase_sector(&d, 0x2000U));
  TEST_ASSERT_EQUAL_INT(W25Q64_OP_ERASE, ex.op[0]);
  TEST_ASSERT_EQUAL_HEX32(0x2000U, ex.addr[0]);
}

static void test_exec_errors_and_timeout(void)
{
  w25q64_t d;
  uint8_t b[4] = { 0U };
  uint8_t sr1 = 0U;

  ex_use(&d);
  ex.st = DEV_ERR_BUS;
  TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, w25q64_erase_sector(&d, 0U));
  TEST_ASSERT_EQUAL_UINT(1U, ex.calls);
  TEST_ASSERT_EQUAL_INT(DEV_ERR_BUS, w25q64_read(&d, 0U, b, sizeof(b)));
  TEST_ASSERT_EQUAL_INT(DEV_ERR_PARAM, w25q64_write_page(&d, 0xFFU, b, sizeof(b)));

  ex_use(&d);
  ex.busy_left = 100000U;
  TEST_ASSERT_EQUAL_INT(DEV_ERR_TIMEOUT, w25q64_write_page(&d, 0U, b, sizeof(b)));
  TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_read_status(&d, &sr1));
  TEST_ASSERT_EQUAL_HEX8(W25Q64_SR1_BUSY, sr1);

  ex_use(&d);
  TEST_ASSERT_EQUAL_INT(DEV_OK, w25q64_read_jedec_id(&d, b));
  TEST_ASSERT_EQUAL_INT(W25Q64_OP_JEDEC, ex.op[0]);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_init_reads_jedec_id);
  RUN_TEST(test_capture_jedec_frame);
  RUN_TEST(test_init_no_chip_reads_ff);
  RUN_TEST(test_init_other_chip_rejected);
  RUN_TEST(test_init_spi_error_releases_cs);
  RUN_TEST(test_init_null_params);
  RUN_TEST(test_write_page_command_sequence);
  RUN_TEST(test_write_page_without_wel_is_not_programmed);
  RUN_TEST(test_write_page_busy_timeout);
  RUN_TEST(test_write_page_rejects_page_crossing);
  RUN_TEST(test_write_page_full_page_allowed);
  RUN_TEST(test_write_page_spi_error_during_program);
  RUN_TEST(test_write_page_spi_error_while_polling_busy);
  RUN_TEST(test_read_data_returns_miso_bytes);
  RUN_TEST(test_read_rejects_out_of_range);
  RUN_TEST(test_erase_sector_busy_timeout);
  RUN_TEST(test_erase_sector_completes);
  RUN_TEST(test_erase_sector_spi_error_on_command);
  RUN_TEST(test_erase_sector_rejects_unaligned);
  RUN_TEST(test_erase_sector_without_wel);
  RUN_TEST(test_lock_wraps_whole_write_page);
  RUN_TEST(test_lock_released_after_error);
  RUN_TEST(test_lock_timeout_sends_nothing);
  RUN_TEST(test_lock_wraps_read_and_status);
  RUN_TEST(test_exec_read_is_split_into_pages);
  RUN_TEST(test_exec_write_and_erase_wait_in_client);
  RUN_TEST(test_exec_errors_and_timeout);
  return UNITY_END();
}
