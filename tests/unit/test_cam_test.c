/**
  * @file    test_cam_test.c
  * @brief   ЛР3 (I07): команда CAM TEST (cam_test.c) — ініціалізація OV7670 по SCCB
  *          і один кадр через Platform_CameraCapture().
  *
  *          Камера — регістри fake_i2c за адресою 0x21 (SCCB у fake_platform),
  *          захоплення — fake_camera (кадр із байтів (uint8_t)i). Сам алгоритм
  *          захоплення по DVP перевіряє test_camera_dvp.c.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "app_config.h"
#include "app_tasks.h"
#include "cam_test.h"
#include "cmd.h"
#include "crc32.h"
#include "evt.h"
#include "frame_export.h"
#include "frame_store.h"
#include "fake_camera.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "ov7670.h"
#include "stats.h"

static char out[16384];
static const char *line_cmd;

static void run_line(void)
{
  Cmd_Execute(line_cmd);
}

static void run_flush(void)
{
  (void)Evt_Flush(8U);
}

static const char *capture(void (*fn)(void))
{
  FILE *tmp = tmpfile();
  int saved;
  size_t n;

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

static const char *cmd(const char *line)
{
  line_cmd = line;
  return capture(run_line);
}

static uint8_t *add_camera(void)
{
  uint8_t *r = fake_i2c_add_device(OV7670_I2C_ADDR);

  r[OV7670_REG_PID] = OV7670_PID_VALUE;
  r[OV7670_REG_VER] = OV7670_VER_VALUE;
  return r;
}

void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  fake_camera_reset();
  AppTasks_Init();                /* таблиця задач і LAT — для виводу STATS */
  CamTest_Reset();
  CamTest_ResetStats();
  Evt_Init();
}

void tearDown(void)
{
}

/* Камера на місці: CAM,init ok, кадр 38 400 Б, EVT capture_start/done, STAT camera */
static void test_cam_test_inits_and_captures_one_frame(void)
{
  uint8_t *r = add_camera();
  const char *o;
  char exp[160];
  size_t bytes = 0U;
  const uint8_t *frame;

  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=ok,pid=0x76,ver=0x73,clkrc=0x0F,"
                                 "failed_reg=0x00\r\n"));
  TEST_ASSERT_EQUAL_HEX8(TBD_CAMERA_CLKRC, r[OV7670_REG_CLKRC]);   /* CLKRC записано */

  frame = CamTest_Frame(&bytes);
  TEST_ASSERT_EQUAL_UINT(CAMERA_FRAME_BYTES, bytes);
  /* fake_camera дає байт i = i; датчик — молодший байт пікселя першим, тож після
   * перестановки (CAMERA_RGB565_SWAP, лог 23) кожна пара переставлена */
  TEST_ASSERT_EQUAL_HEX8(0x01U, frame[0]);
  TEST_ASSERT_EQUAL_HEX8(0x00U, frame[1]);
  TEST_ASSERT_EQUAL_HEX8(0x05U, frame[4]);
  TEST_ASSERT_EQUAL_HEX8(0x04U, frame[5]);
  /* кадр одразу після init: дочекались сходження AEC/AWB */
  TEST_ASSERT_EQUAL_UINT32(TBD_CAMERA_AEC_SETTLE_MS, fake_platform.delay_total_ms - OV7670_RESET_DELAY_MS);
  snprintf(exp, sizeof(exp),
           "CAM,result,status=ok,bytes=38400,lines=120,short=0,vglitch=0,capture_us=530000,"
           "crc=0x%08lX,settle_ms=%u\r\n", (unsigned long)crc32_compute(frame, bytes),
           (unsigned)TBD_CAMERA_AEC_SETTLE_MS);
  TEST_ASSERT_NOT_NULL(strstr(o, exp));

  /* параметри захоплення — з app_config.h (docs/camera.md §3–4) */
  TEST_ASSERT_EQUAL_UINT32(1U, fake_camera.calls);
  TEST_ASSERT_EQUAL_UINT16(CAMERA_WIDTH, fake_camera.last_cfg.width);
  TEST_ASSERT_EQUAL_UINT16(CAMERA_HEIGHT, fake_camera.last_cfg.height);
  TEST_ASSERT_EQUAL_UINT8(CAMERA_BPP, fake_camera.last_cfg.bytes_per_pixel);
  TEST_ASSERT_EQUAL_UINT32(TBD_CAMERA_VSYNC_MIN_US, fake_camera.last_cfg.vsync_min_us);
  TEST_ASSERT_EQUAL_UINT(CAMERA_FRAME_BYTES, fake_camera.last_cap);

  /* metrics-spec §3.3: capture_start → capture_done */
  TEST_ASSERT_EQUAL_UINT(2U, Evt_Pending());
  o = capture(run_flush);
  TEST_ASSERT_NOT_NULL(strstr(o, " name=capture_start\r\n"));
  TEST_ASSERT_NOT_NULL(strstr(o, " name=capture_done\r\n"));

  /* metrics-spec §3.2: тривалість — STAT name=camera */
  TEST_ASSERT_EQUAL_UINT32(1U, CamTest_Stat()->count);
  o = cmd("STATS");
  TEST_ASSERT_NOT_NULL(strstr(o, "STAT name=camera n=1 min_us=530000 avg_us=530000 max_us=530000\r\n"));
  (void)cmd("STATS RESET");
  TEST_ASSERT_EQUAL_UINT32(0U, CamTest_Stat()->count);

  /* повторний CAM TEST не ініціалізує камеру вдруге */
  o = cmd("CAM TEST");
  TEST_ASSERT_NULL(strstr(o, "CAM,init"));
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,result,status=ok,"));
  TEST_ASSERT_NOT_NULL(strstr(o, ",settle_ms=0\r\n"));      /* AEC уже зійшовся */
  TEST_ASSERT_EQUAL_UINT32(2U, fake_camera.calls);
}

/* ЛР3: камера налаштовується при старті (App_Init → CamTest_Init); кадр через
 * ≥ TBD_CAMERA_AEC_SETTLE_MS — без очікування, із увімкненими AEC/AGC/AWB */
static void test_init_at_boot_then_capture_without_settle_wait(void)
{
  uint8_t *r = add_camera();
  const char *o;

  o = capture(CamTest_Init);
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=ok,"));
  TEST_ASSERT_EQUAL_HEX8(OV7670_COM8_AUTO, r[OV7670_REG_COM8]);
  o = capture(CamTest_Init);                       /* повторно — нічого */
  TEST_ASSERT_EQUAL_STRING("", o);

  fake_platform.now_ms += TBD_CAMERA_AEC_SETTLE_MS;  /* чекали EXIT_DELAY і т. ін. */
  fake_platform.delay_total_ms = 0U;
  o = cmd("CAM TEST");
  TEST_ASSERT_NULL(strstr(o, "CAM,init"));
  TEST_ASSERT_NOT_NULL(strstr(o, ",settle_ms=0\r\n"));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_platform.delay_total_ms);

  /* камери немає при старті — CAM,init з причиною, повтор при першому кадрі */
  CamTest_Reset();
  fake_i2c_reset();
  o = capture(CamTest_Init);
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=nack,"));
  r = add_camera();
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=ok,"));
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,result,status=ok,"));
}

/* CAM REG — читання / запис регістра OV7670 для підбору на стенді */
static void test_cam_reg_read_write_and_params(void)
{
  uint8_t *r = add_camera();
  const char *o;

  o = cmd("CAM REG 13");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=ok,"));         /* init за потреби */
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,reg,op=read,reg=0x13,val=0xE7,status=ok\r\n"));
  o = cmd("CAM REG 24 70");
  TEST_ASSERT_EQUAL_STRING("CAM,reg,op=write,reg=0x24,val=0x70,status=ok\r\n", o);
  TEST_ASSERT_EQUAL_HEX8(0x70U, r[0x24U]);
  o = cmd("CAM REG 0x55  1f");
  TEST_ASSERT_EQUAL_STRING("CAM,reg,op=write,reg=0x55,val=0x1F,status=ok\r\n", o);

  TEST_ASSERT_EQUAL_STRING("CAM,reg,status=param\r\n", cmd("CAM REG zz"));
  TEST_ASSERT_EQUAL_STRING("CAM,reg,status=param\r\n", cmd("CAM REG 100"));
  TEST_ASSERT_EQUAL_STRING("CAM,reg,status=param\r\n", cmd("CAM REG 13 1FF"));
  TEST_ASSERT_EQUAL_STRING("CAM,reg,status=param\r\n", cmd("CAM REG 13 x"));
  TEST_ASSERT_EQUAL_STRING("CAM,reg,status=param\r\n", cmd("CAM REG 13 7 8"));

  /* камера пропала — помилка шини в status */
  fake_i2c_reset();
  o = cmd("CAM REG 13");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,reg,op=read,reg=0x13,val=0x00,status=nack\r\n"));

  /* камери не було з самого початку — лише CAM,init з причиною */
  CamTest_Reset();
  o = cmd("CAM REG 13");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=nack,"));
  TEST_ASSERT_NULL(strstr(o, "CAM,reg,op"));
}

/* Камери немає / не та: кадр не знімається, причина — у CAM,init */
static void test_cam_test_reports_missing_or_wrong_camera(void)
{
  const char *o = cmd("CAM TEST");

  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=nack,pid=0x00,ver=0x00,"));
  TEST_ASSERT_NULL(strstr(o, "CAM,result"));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_camera.calls);

  add_camera()[OV7670_REG_PID] = 0x77U;
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=wrong_id,pid=0x77,"));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_camera.calls);
}

/* SCCB не відповідає вчасно: статус timeout, кадру немає. Зупинку посеред таблиці
 * (failed_reg) перевіряє test_ov7670.c::test_configure_stops_on_failed_register. */
static void test_cam_test_reports_failed_register(void)
{
  const char *o;

  add_camera();
  fake_platform.sccb_status = DEV_ERR_TIMEOUT;
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=timeout,"));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_camera.calls);

  fake_platform.sccb_status = DEV_OK;          /* камера ожила — наступний CAM TEST */
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,init,status=ok,"));
  TEST_ASSERT_EQUAL_UINT32(1U, fake_camera.calls);
}

/* Помилки захоплення — назва статусу з docs/camera.md §4; STAT лише для вдалих */
static void test_cam_test_capture_errors(void)
{
  const char *o;

  add_camera();
  fake_camera.status = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  fake_camera.cycles = 1500000U;
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,result,status=vsync_timeout,bytes=0,lines=0,"));
  TEST_ASSERT_EQUAL_UINT32(0U, CamTest_Stat()->count);

  fake_camera.status = PLATFORM_CAM_ERR_SHORT_FRAME;
  fake_camera.short_lines = 3U;
  fake_camera.vsync_glitches = 2U;
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "status=short_frame,bytes=38400,lines=120,short=3,vglitch=2,"));

  fake_camera.status = PLATFORM_CAM_ERR_HREF_TIMEOUT;
  TEST_ASSERT_NOT_NULL(strstr(cmd("CAM TEST"), "status=href_timeout,"));
  fake_camera.status = PLATFORM_CAM_ERR_PCLK_TIMEOUT;
  TEST_ASSERT_NOT_NULL(strstr(cmd("CAM TEST"), "status=pclk_timeout,"));
  fake_camera.status = PLATFORM_CAM_ERR_OVERFLOW;
  TEST_ASSERT_NOT_NULL(strstr(cmd("CAM TEST"), "status=overflow,"));
  fake_camera.status = PLATFORM_CAM_ERR_ARG;
  TEST_ASSERT_NOT_NULL(strstr(cmd("CAM TEST"), "status=arg,"));
  TEST_ASSERT_EQUAL_UINT32(0U, CamTest_Stat()->count);
}

/* Розбір рядка і довідка */
static void test_cam_test_line_parsing_and_help(void)
{
  size_t bytes = 1U;

  TEST_ASSERT_FALSE(CamTest_LineCommand(NULL));
  TEST_ASSERT_FALSE(CamTest_LineCommand("CAM"));
  TEST_ASSERT_FALSE(CamTest_LineCommand("CAM TESTX"));
  TEST_ASSERT_NOT_NULL(CamTest_Frame(NULL));
  (void)CamTest_Frame(&bytes);
  TEST_ASSERT_EQUAL_UINT(0U, bytes);
  TEST_ASSERT_NOT_NULL(strstr(cmd("HELP"), "CAM TEST (OV7670: init + 1 frame QQVGA RGB565)"));
}

/* ---- K04: режим пропуску пікселів (CAM SKIP), за замовчуванням вимкнено -------------------- */

static void test_cam_skip_default_off_and_command_params(void)
{
  TEST_ASSERT_FALSE(CamTest_SkipMode());
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=0\r\n", cmd("CAM SKIP"));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=1\r\n", cmd("CAM SKIP 1"));
  TEST_ASSERT_TRUE(CamTest_SkipMode());
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=1\r\n", cmd("CAM SKIP"));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,status=param\r\n", cmd("CAM SKIP 2"));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,status=param\r\n", cmd("CAM SKIP x"));
  TEST_ASSERT_TRUE(CamTest_SkipMode());                          /* помилкове значення режим не змінює */
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=0\r\n", cmd("CAM SKIP 0"));
  TEST_ASSERT_FALSE(CamTest_SkipMode());
  TEST_ASSERT_FALSE(CamTest_LineCommand("CAM SKIPX"));

  /* K04 (Д1): пробіли після команди — те саме, що без параметра; перед параметром — пропускаються */
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=0\r\n", cmd("CAM SKIP "));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=0\r\n", cmd("CAM SKIP   "));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=1\r\n", cmd("CAM SKIP  1"));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=1\r\n", cmd("CAM SKIP "));
  TEST_ASSERT_EQUAL_STRING("CAM,skip,status=param\r\n", cmd("CAM SKIP 1 "));   /* хвіст після параметра — помилка */
  TEST_ASSERT_EQUAL_STRING("CAM,skip,mode=0\r\n", cmd("CAM SKIP 0"));

  /* під час захоплення режим не міняється */
  TEST_ASSERT_TRUE(CamTest_BusyEnter());
  TEST_ASSERT_EQUAL_STRING("CAM,busy,op=skip,reason=capture\r\n", cmd("CAM SKIP 1"));
  TEST_ASSERT_FALSE(CamTest_SkipMode());
  CamTest_BusyExit();

  (void)cmd("CAM SKIP 1");
  CamTest_Reset();                                               /* перезапуск: знову за замовчуванням */
  TEST_ASSERT_FALSE(CamTest_SkipMode());
}

static void test_cam_test_in_skip_mode_gives_reduced_frame_with_marker(void)
{
  const char *o;
  uint16_t w = 0U;
  uint16_t h = 0U;
  uint8_t  fmt = 0U;
  size_t   bytes = 0U;

  (void)add_camera();
  (void)cmd("CAM SKIP 1");
  o = cmd("CAM TEST");
  TEST_ASSERT_EQUAL_UINT8(1U, fake_camera.last_cfg.skip);
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,result,status=ok,bytes=9600,lines=60,short=0,vglitch=0,"));
  TEST_ASSERT_NOT_NULL(strstr(o, ",skip=2\r\n"));
  (void)CamTest_Frame(&bytes);
  CamTest_FrameGeometry(&w, &h, &fmt);
  TEST_ASSERT_EQUAL_UINT(9600U, bytes);
  TEST_ASSERT_EQUAL_UINT16(80U, w);
  TEST_ASSERT_EQUAL_UINT16(60U, h);
  TEST_ASSERT_EQUAL_UINT8(FRAME_FORMAT_RGB565_SKIP2, fmt);

  o = cmd("CAM EXPORT");                                         /* розміри і позначка — у FRAME_BEGIN */
  TEST_ASSERT_NOT_NULL(strstr(o, "FRAME_BEGIN id=0 seq=0 w=80 h=60 fmt=RGB565 len=9600 crc32="));
  TEST_ASSERT_NOT_NULL(strstr(o, " chunk=32 skip=2\r\n"));
  FrameExport_Abort();

  /* повернули режим 0: наступний кадр повний, рядки як у ЛР3 (без хвоста skip) */
  (void)cmd("CAM SKIP 0");
  o = cmd("CAM TEST");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,result,status=ok,bytes=38400,lines=120,"));
  TEST_ASSERT_NULL(strstr(o, "skip="));
  CamTest_FrameGeometry(&w, &h, NULL);
  TEST_ASSERT_EQUAL_UINT16(160U, w);
  TEST_ASSERT_EQUAL_UINT16(120U, h);
  TEST_ASSERT_EQUAL_UINT8(0U, fake_camera.last_cfg.skip);
  CamTest_FrameGeometry(NULL, NULL, &fmt);
  TEST_ASSERT_EQUAL_UINT8(FRAME_FORMAT_RGB565, fmt);
  TEST_ASSERT_TRUE(strstr(cmd("CAM EXPORT"), "w=160 h=120 fmt=RGB565 len=38400 crc32=") != NULL);
  FrameExport_Abort();
}

static void test_cam_export_refuses_short_frame_of_any_geometry(void)
{
  (void)add_camera();
  (void)cmd("CAM SKIP 1");
  fake_camera.status = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;           /* кадру немає: 0 байтів */
  (void)cmd("CAM TEST");
  TEST_ASSERT_EQUAL_STRING("CAM,export,status=no_frame\r\n", cmd("CAM EXPORT"));
}


/* K04 (Д2): CAM PATTERN у режимі skip — той самий малюнок, прорідений як кадр камери: еталон
 * для tools/frame_decode.py --expect-test-pattern (subsample() у Python: рядки й стовпці 0, 2, 4, …) */
static void test_cam_pattern_in_skip_mode_is_the_decimated_full_pattern(void)
{
  static uint8_t full[CAMERA_FRAME_BYTES];
  uint8_t ref[(CAMERA_WIDTH / 2) * (CAMERA_HEIGHT / 2) * CAMERA_BPP];
  size_t k = 0U;
  size_t bytes = 0U;
  uint16_t w = 0U;
  uint16_t h = 0U;
  uint8_t fmt = 0U;
  const uint8_t *frame;
  const char *o;
  char expect[64];

  CamTest_FillTestPattern(full, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT);
  for (unsigned y = 0U; y < CAMERA_HEIGHT; y += 2U)
  {
    for (unsigned x = 0U; x < CAMERA_WIDTH; x += 2U)
    {
      ref[k++] = full[((y * CAMERA_WIDTH) + x) * 2U];
      ref[k++] = full[(((y * CAMERA_WIDTH) + x) * 2U) + 1U];
    }
  }
  TEST_ASSERT_EQUAL_size_t(sizeof(ref), k);

  /* режим 0: повний кадр, рядок без skip (ЛР3) */
  o = cmd("CAM PATTERN");
  TEST_ASSERT_NOT_NULL(strstr(o, "CAM,pattern,bytes=38400,crc="));
  TEST_ASSERT_NULL(strstr(o, "skip="));

  (void)cmd("CAM SKIP 1");
  o = cmd("CAM PATTERN");
  snprintf(expect, sizeof(expect), "CAM,pattern,bytes=9600,crc=0x%08lX,skip=2\r\n",
           (unsigned long)crc32_compute(ref, sizeof(ref)));
  TEST_ASSERT_EQUAL_STRING(expect, o);
  frame = CamTest_Frame(&bytes);
  TEST_ASSERT_EQUAL_size_t(sizeof(ref), bytes);
  TEST_ASSERT_EQUAL_MEMORY(ref, frame, sizeof(ref));
  CamTest_FrameGeometry(&w, &h, &fmt);
  TEST_ASSERT_EQUAL_UINT16(80U, w);
  TEST_ASSERT_EQUAL_UINT16(60U, h);
  TEST_ASSERT_EQUAL_UINT8(FRAME_FORMAT_RGB565_SKIP2, fmt);

  o = cmd("CAM EXPORT");                                         /* експорт бачить зменшений кадр із позначкою */
  TEST_ASSERT_NOT_NULL(strstr(o, "FRAME_BEGIN id=0 seq=0 w=80 h=60 fmt=RGB565 len=9600 crc32="));
  TEST_ASSERT_NOT_NULL(strstr(o, " chunk=32 skip=2\r\n"));
  FrameExport_Abort();

  (void)cmd("CAM SKIP 0");                                       /* знову повний кадр: геометрія повернулась */
  (void)cmd("CAM PATTERN");
  CamTest_FrameGeometry(&w, &h, &fmt);
  TEST_ASSERT_EQUAL_UINT16(160U, w);
  TEST_ASSERT_EQUAL_UINT8(FRAME_FORMAT_RGB565, fmt);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_cam_test_inits_and_captures_one_frame);
  RUN_TEST(test_cam_test_reports_missing_or_wrong_camera);
  RUN_TEST(test_cam_test_reports_failed_register);
  RUN_TEST(test_cam_test_capture_errors);
  RUN_TEST(test_cam_test_line_parsing_and_help);
  RUN_TEST(test_init_at_boot_then_capture_without_settle_wait);
  RUN_TEST(test_cam_reg_read_write_and_params);
  RUN_TEST(test_cam_skip_default_off_and_command_params);
  RUN_TEST(test_cam_test_in_skip_mode_gives_reduced_frame_with_marker);
  RUN_TEST(test_cam_export_refuses_short_frame_of_any_geometry);
  RUN_TEST(test_cam_pattern_in_skip_mode_is_the_decimated_full_pattern);
  return UNITY_END();
}
