/**
  * @file    test_firmware.c
  * @brief   ЛР3 (I10): єдина прошивка SmartLock на ПК — той самий набір файлів App/, що й
  *          у firmware.mk (tests/Makefile, APP_OBJS_firmware = усі *.c з App/).
  *
  *          Тест лінкує всю прошивку, тож новий модуль без сильних символів чи два модулі з одним
  *          символом ламають збірку тут. Перевіряє VER і довідку після старту App_Init().
  *          Залізо — fake_platform, fake_i2c, fake_w25q64 (модель W25Q64 у RAM) і fake_camera.
  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "camera.h"
#include "capture_vectors.h"
#include "cmd.h"
#include "event_queue.h"
#include "evt.h"
#include "fake_camera.h"
#include "fake_delay.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_w25q64.h"
#include "frame_export.h"
#include "frame_store.h"
#include "mock_spi.h"
#include "ov7670.h"
#include "perf.h"
#include "sched.h"
#include "self_test.h"
#include "sl_buttons.h"
#include "sl_camera_link.h"
#include "sl_env.h"
#include "sl_fsm.h"
#include "sl_journal.h"
#include "sl_security.h"
#include "smartlock_hooks.h"

/* ---- перехоплення stdout ------------------------------------------------------- */
static char out[1 << 17];
static const char *line_cmd;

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

static void run_line(void) { Cmd_Execute(line_cmd); }

static const char *cmd(const char *line)
{
  line_cmd = line;
  return capture(run_line);
}

static uint32_t s_t;

static void boot(void)
{
  App_Init();
}

/* ---- стенд: модулі ЛР2 + камера, Flash — модель W25Q64 --------------------------- */
static void bench(void)
{
  uint8_t *r = fake_i2c_add_device(LSM303D_I2C_ADDR);
  uint8_t *cam;

  r[LSM303D_REG_WHO_AM_I] = LSM303D_WHO_AM_I_VALUE;
  memcpy(&r[LSM303D_REG_OUT_X_L_A | LSM303D_AUTO_INC], &cap_st_lsm303d_xyz_wire[CAP_ST_LSM303D_XYZ_OFFSET], 6U);
  fake_i2c_add_device(0x6BU)[0x0FU] = 0xD4U;
  cam = fake_i2c_add_device(OV7670_I2C_ADDR);
  cam[OV7670_REG_PID] = OV7670_PID_VALUE;
  cam[OV7670_REG_VER] = OV7670_VER_VALUE;
  fake_platform.vsync_hz    = 30U;
  fake_platform.flash_model = 1;
}

void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  mock_spi_reset();
  fake_w25q64_reset();
  fake_delay_reset();
  fake_camera_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status   = DEV_ERR_STATE;
  app_devices.baro_status  = DEV_ERR_STATE;
  app_devices.flash_status = DEV_ERR_STATE;
  app_devices.accel_status = DEV_ERR_STATE;
  SmartLock_JournalInit();
  SmartLock_ButtonsInit();
  SmartLock_SecurityInit();
  SmartLock_EnvInit();
  FrameExport_Abort();
  Evt_Init();
  Cmd_Reset();
  bench();
  s_t = 0U;
}

void tearDown(void)
{
}

/* ============================================================================ */

/* VER — той самий рядок BUILD, коли термінал відкрито вже після старту */
static void test_ver_and_help(void)
{
  char banner[96];

  (void)capture(boot);
  snprintf(banner, sizeof(banner), "BUILD,fw=SmartLock,lab=LR3,git=%s,cpu_hz=1000000,loop=superloop\r\n",
           GIT_HASH);
  TEST_ASSERT_EQUAL_STRING(banner, cmd("VER"));
  TEST_ASSERT_NOT_NULL(strstr(cmd("HELP"), "| VER |"));
  TEST_ASSERT_NOT_NULL(strstr(cmd("HELP"), "CAM LOAD <frame_id>"));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_ver_and_help);
  return UNITY_END();
}
