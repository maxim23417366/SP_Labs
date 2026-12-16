/**
  * @file    test_app.c
  * @brief   App_Init (app.c) без плати.
  *
  *          Тест на час виконання App_Init
  *          перенаправляє stdout (дескриптор 1) у тимчасовий файл і потім
  *          порівнює текст. ST-рядки йдуть через вивід self_test.c: App_Init()
  *          налаштовує його на printf("%s\n") (як на платі), а для окремих
  *          команд setUp() ставить такий самий вивід. Тому ST-рядки
  *          закінчуються "\n", а службові рядки команд — "\r\n".
  *          Залізо — fake_platform, fake_i2c і mock_spi, як у test_stand_test.c.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"
#include "app.h"
#include "capture_vectors.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "fake_sensors.h"
#include "event_queue.h"
#include "mock_spi.h"
#include "platform.h"
#include "sched.h"
#include "self_test.h"
#include "sl_security.h"
#include "smartlock_hooks.h"

/* ---- перехоплення stdout ------------------------------------------------------- */
static char out[16384];

/* Виконати fn з stdout у файлі; між початком і кінцем не можна викликати TEST_ASSERT */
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

/* Вивід ST-рядків, як self_test_uart_output() в app.c */
static void stdout_line(const char *line, void *ctx)
{
  (void)ctx;
  printf("%s\n", line);
}

/* ---- fake-стенд: стан запису uart_selftest.sr (без MPU-6050) -------------------- */
static void bench(void)
{
  uint8_t *r = fake_i2c_add_device(LSM303D_I2C_ADDR);
  r[LSM303D_REG_WHO_AM_I] = LSM303D_WHO_AM_I_VALUE;
  memcpy(&r[LSM303D_REG_OUT_X_L_A | LSM303D_AUTO_INC], &cap_st_lsm303d_xyz_wire[CAP_ST_LSM303D_XYZ_OFFSET], 6U);
  fake_i2c_add_device(0x6BU)[0x0FU] = 0xD4U;
  uint8_t *cam = fake_i2c_add_device(0x21U);
  cam[0x0AU] = 0x76U;
  cam[0x0BU] = 0x73U;
  fake_platform.vsync_hz = 30U;
  mock_spi_set_miso(0U, cap_w25q64_jedec_miso, sizeof(cap_w25q64_jedec_miso));
  mock_spi_set_miso(1U, cap_w25q64_jedec_miso, sizeof(cap_w25q64_jedec_miso));
}

void setUp(void)
{
  fake_i2c_reset();
  mock_spi_reset();
  fake_platform_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  /* «ще не ініціалізовано»: інакше нульова структура означала б DEV_OK */
  app_devices.mpu_status   = DEV_ERR_STATE;
  app_devices.baro_status  = DEV_ERR_STATE;
  app_devices.flash_status = DEV_ERR_STATE;
  app_devices.accel_status = DEV_ERR_STATE;
  SelfTest_SetOutput(stdout_line, NULL);
  bench();
}

void tearDown(void)
{
}

/* ============================================================================ */

static void test_app_init_brings_up_and_runs_selftest(void)
{
  SelfTest_SetOutput(NULL, NULL);   /* вивід налаштовує сам App_Init() */
  fake_platform.stack_used = 712U;
  fake_platform.heap.arena = 1460U;
  fake_platform.heap.used  = 1300U;
  fake_platform.heap.free  = 160U;
  const char *o = capture(App_Init);

  TEST_ASSERT_EQUAL_UINT(1U, fake_platform.bringup_calls);
  TEST_ASSERT_EQUAL(DEV_OK, app_devices.flash_status);
  TEST_ASSERT_EQUAL(DEV_OK, app_devices.accel_status);
  TEST_ASSERT_EQUAL(DEV_ERR_NACK, app_devices.mpu_status);
  TEST_ASSERT_EQUAL(DEV_ERR_NACK, app_devices.baro_status);
  /* ЛР3: перший рядок логу — ідентифікатор збірки (методичка §5.2) */
  static const char banner[] = "BUILD,fw=SmartLock,lab=LR3,git=nogit,cpu_hz=1000000,loop=superloop\r\n";
  TEST_ASSERT_EQUAL_STRING_LEN(banner, o, sizeof(banner) - 1U);
  o += sizeof(banner) - 1U;
  /* ЛР3: після App_Init() таблиця задач Super Loop запущена */
  TEST_ASSERT_TRUE(Sched_Started());
  TEST_ASSERT_EQUAL_INT(8, Sched_Count());   /* I09: + camera */
  /* ЛР3 (I06): останні рядки старту — фактична пам'ять (docs/metrics-spec.md §3.6) */
  TEST_ASSERT_NOT_NULL(strstr(o, "STACK reserved=1024 used=712 free=312\r\n"
                                 "HEAP arena=1460 used=1300 free=160\r\n"));
  /* Self-test, підсумок і довідка — в одному потоці, у порядку плати */
  TEST_ASSERT_EQUAL_STRING_LEN("\n# SmartLock selftest v2 (LR2)\nI2C,scan,0x1D,0x21,0x6B\n"
                               "ST,START\nST,UART,OK,baud=115200\n", o, 79);
  TEST_ASSERT_NOT_NULL(strstr(o, "ST,MPU6050,SKIP,err=nack,note=GY-521_faulty_FR06_on_LSM303D\n"));
  TEST_ASSERT_NOT_NULL(strstr(o, "ST,BMP180,FAIL,err=nack\n"));
  TEST_ASSERT_NOT_NULL(strstr(o, "ST,SUMMARY,FAIL,ok=6,warn=1,fail=2,skip=1\n"));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_app_init_brings_up_and_runs_selftest);
  return UNITY_END();
}
