/**
  * @file    test_frames.c
  * @brief   Кадри на рівні App/ (frames.c): монтування кадрів (Frames_Init).
  *
  *          Флешка — fake_w25q64 (модель W25Q64 у RAM) через справжній драйвер.
  *          «Перезапуск» — повторні Storage_Init() і Frames_Init() з тим самим
  *          вмістом Flash. Вивід перехоплюється, як у test_app.c.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "app.h"
#include "fake_delay.h"
#include "fake_platform.h"
#include "fake_w25q64.h"
#include "flash_layout.h"
#include "frames.h"
#include "sl_journal.h"
#include "storage.h"

/* ---- перехоплення stdout --------------------------------------------------------- */
static char out[1 << 20];

static const char *capture(void (*fn)(void))
{
  FILE *tmp = tmpfile();
  int saved;
  size_t n = 0U;

  out[0] = '\0';
  if (tmp == NULL) { return out; }
  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  fn();
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(out, 1U, sizeof(out) - 1U, tmp);
  out[n] = '\0';
  fclose(tmp);
  return out;
}

static void boot(void)
{
  Storage_Init();
  Frames_Init();
}

static void flash_present(void)
{
  app_devices.flash_status = w25q64_init(&app_devices.flash, fake_w25q64_bus(), fake_delay_ms);
  TEST_ASSERT_EQUAL(DEV_OK, app_devices.flash_status);
}

void setUp(void)
{
  fake_platform_reset();
  fake_w25q64_reset();
  fake_delay_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.flash_status = DEV_ERR_STATE;
  SmartLock_JournalInit();
}

void tearDown(void)
{
  TEST_ASSERT_EQUAL_UINT(0U, fake_w25q64_protocol_errors());
}

/* ---- без флешки -------------------------------------------------------------------- */

static void test_without_flash_frames_are_off(void)
{
  const char *o = capture(boot);

  TEST_ASSERT_NOT_NULL(strstr(o, "FRM,MOUNT,err=state,note=flash_absent\r\n"));
  TEST_ASSERT_FALSE(Frames_Ready());
}

static void test_mount_error_reported(void)
{
  const char *o;

  flash_present();
  fake_w25q64_fail_transfers(1U, DEV_ERR_BUS);
  o = capture(Frames_Init);
  TEST_ASSERT_EQUAL_STRING("FRM,MOUNT,err=bus\r\n", o);
  TEST_ASSERT_FALSE(Frames_Ready());
}

static void test_first_mount_line(void)
{
  const char *o;

  flash_present();
  o = capture(boot);
  TEST_ASSERT_NOT_NULL(strstr(o, "FRM,MOUNT,frames=0,next_id=1,us="));
  TEST_ASSERT_TRUE(Frames_Ready());
}

/* ---- кадри ------------------------------------------------------------------------------ */

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_without_flash_frames_are_off);
  RUN_TEST(test_mount_error_reported);
  RUN_TEST(test_first_mount_line);
  return UNITY_END();
}
