/**
  * @file    test_frame_export.c
  * @brief   ЛР3 (I08): формування рядка FRM (FrameExport_FormatChunk) і тестовий малюнок
  *          кадру (CamTest_FillTestPattern) — контрольні пікселі збігаються з
  *          tools/test_frame_decode.py. Останній тест пише лог для `make tools`.
  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "cam_test.h"
#include "cmd.h"
#include "crc32.h"
#include "evt.h"
#include "fake_camera.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "frame_export.h"
#include "ov7670.h"
#include "sched.h"
#include "sl_buttons.h"
#include "sl_env.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "sl_security.h"


void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  fake_camera_reset();
  /* Super Loop без сенсорів і Flash: модулі sl_* бачать «пристрій відсутній» */
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status   = DEV_ERR_NACK;
  app_devices.baro_status  = DEV_ERR_NACK;
  app_devices.flash_status = DEV_ERR_NACK;
  app_devices.accel_status = DEV_ERR_NACK;
  SmartLock_JournalInit();
  SmartLock_ButtonsInit();
  SmartLock_SecurityInit();
  SmartLock_EnvInit();
  AppTasks_Init();
  CamTest_Reset();
  FrameExport_Abort();
  Evt_Init();
}

void tearDown(void)
{
  FrameExport_Abort();
}

/* Рядок FRM: зсув, hex великими літерами, межа буфера */
static void test_format_chunk(void)
{
  const uint8_t d[3] = { 0x00U, 0xABU, 0x5FU };
  char buf[32];

  TEST_ASSERT_EQUAL_INT(19, FrameExport_FormatChunk(buf, sizeof(buf), 64U, d, 3U));
  TEST_ASSERT_EQUAL_STRING("FRM off=64 d=00AB5F", buf);
  TEST_ASSERT_EQUAL_INT(-1, FrameExport_FormatChunk(buf, 19U, 64U, d, 3U));   /* немає місця на '\0' */
  TEST_ASSERT_EQUAL_INT(-1, FrameExport_FormatChunk(NULL, sizeof(buf), 0U, d, 3U));
  TEST_ASSERT_EQUAL_INT(-1, FrameExport_FormatChunk(buf, sizeof(buf), 0U, NULL, 3U));
}

/* Тестовий малюнок: ті самі контрольні пікселі, що в tools/test_frame_decode.py */
static void test_pattern_reference_pixels(void)
{
  static uint8_t f[CAMERA_FRAME_BYTES];

  memset(f, 0x55, sizeof(f));
  CamTest_FillTestPattern(f, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT);
  TEST_ASSERT_EQUAL_HEX8(0xFFU, f[0]);                       /* біла смуга */
  TEST_ASSERT_EQUAL_HEX8(0xFFU, f[1]);
  TEST_ASSERT_EQUAL_HEX8(0xFFU, f[40]);                      /* x = 20: жовта смуга 0xFFE0 */
  TEST_ASSERT_EQUAL_HEX8(0xE0U, f[41]);
  TEST_ASSERT_EQUAL_HEX8(0x00U, f[(60U * 160U) * 2U]);       /* чорний початок градієнта */
  TEST_ASSERT_EQUAL_HEX8(0xFFU, f[sizeof(f) - 1U]);          /* білий кінець градієнта */
  CamTest_FillTestPattern(NULL, 160U, 120U);                 /* без падіння */
  CamTest_FillTestPattern(f, 1U, 1U);
  TEST_ASSERT_EQUAL_HEX8(0xFFU, f[0]);                       /* width < 2 — буфер не чіпається */
}

/* Експорт тестового малюнка кадру в лог для `make tools`: C → build/frame_export_host.log →
 * frame_decode.py. Рядки беруться так, як їх віддає AO Console: FrameExport_Begin() і
 * FrameExport_NextLine() (без друку), до закінчення експорту. */
#define HOST_LOG "build/frame_export_host.log"

static void test_export_roundtrip_and_host_log(void)
{
  static uint8_t ref[CAMERA_FRAME_BYTES];
  static char    line[160];
  FILE          *f;
  unsigned       frm = 0U;
  bool           end_seen = false;

  CamTest_FillTestPattern(ref, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT);
  f = fopen(HOST_LOG, "wb");
  TEST_ASSERT_NOT_NULL(f);
  (void)fputs("BUILD,fw=SmartLock,lab=LR5,git=host,cpu_hz=1000000,loop=qp\r\n", f);

  TEST_ASSERT_TRUE(FrameExport_Begin(ref, CAMERA_FRAME_BYTES, 0U, (uint16_t)CAMERA_WIDTH,
                                     (uint16_t)CAMERA_HEIGHT, false, line, sizeof(line)));
  TEST_ASSERT_EQUAL_STRING_LEN("FRAME_BEGIN id=0 seq=0 w=160 h=120 fmt=RGB565 len=38400 crc32=", line, 59U);
  TEST_ASSERT_TRUE(FrameExport_Busy());
  (void)fprintf(f, "%s\r\n", line);

  while (FrameExport_NextLine(line, sizeof(line)))
  {
    (void)fprintf(f, "%s\r\n", line);
    if (strncmp(line, "FRM off=", 8U) == 0)
    {
      frm++;
    }
    else if (strncmp(line, "FRAME_END id=0 len=38400 ", 25U) == 0)
    {
      end_seen = true;
    }
  }
  (void)fclose(f);

  TEST_ASSERT_FALSE(FrameExport_Busy());
  TEST_ASSERT_TRUE(end_seen);
  TEST_ASSERT_EQUAL_UINT(1200U, frm);   /* 38 400 Б по 32 Б у рядку */
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_format_chunk);
  RUN_TEST(test_pattern_reference_pixels);
  RUN_TEST(test_export_roundtrip_and_host_log);
  return UNITY_END();
}
