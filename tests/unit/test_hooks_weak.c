/**
  * @file    test_hooks_weak.c
  * @brief   ЛР3 (I02): слабкі точки підключення (smartlock_hooks_weak.c) без
  *          сильних модулів.
  *
  *          У прошивці й решті тестів App/ слабкі хуки заміщені модулями sl_*.c
  *          (K02–K08). Цей бінарник лінкується без sl_*.o (tests/Makefile,
  *          HOOKS_WEAK_SRCS), тож лінкер бере слабкі реалізації — так перевіряється
  *          каркас I02, яким він є до злиття гілок: навантаження на шини і
  *          проходження події від хука до «FSM» через чергу.
  */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "unity.h"

#include "app.h"
#include "app_config.h"
#include "app_tasks.h"
#include "event_queue.h"
#include "fake_i2c.h"
#include "fake_platform.h"
#include "platform.h"
#include "sched.h"
#include "smartlock_hooks.h"

void setUp(void)
{
  fake_platform_reset();
  fake_i2c_reset();
  memset(&app_devices, 0, sizeof(app_devices));
  app_devices.mpu_status  = DEV_ERR_NACK;
  app_devices.baro_status = DEV_ERR_NACK;
  Perf_Init();
  Sched_Init();
  SmartLock_EventsInit();
}

void tearDown(void)
{
}

/* I10: без модулів sl_* STATS повідомляє «DIAG name=modules present=0» */
static void test_weak_diag(void)
{
  static char buf[128];
  FILE *tmp = tmpfile();
  int saved;
  size_t n;

  TEST_ASSERT_NOT_NULL(tmp);
  fflush(stdout);
  saved = dup(1);
  dup2(fileno(tmp), 1);
  SmartLock_PrintDiag();
  fflush(stdout);
  dup2(saved, 1);
  close(saved);
  rewind(tmp);
  n = fread(buf, 1U, sizeof(buf) - 1U, tmp);
  buf[n] = '\0';
  fclose(tmp);
  TEST_ASSERT_EQUAL_STRING("DIAG name=modules present=0\r\n", buf);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_weak_diag);
  return UNITY_END();
}
