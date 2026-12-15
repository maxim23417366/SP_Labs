/**
  ******************************************************************************
  * @file    platform.c
  * @brief   Перевірка периферії МК для App/.
  ******************************************************************************
  */
#include "board.h"
#include "periph_check.h"
#include "platform.h"

/* Platform_DelayMs і Platform_Millis — у platform_os.c (ЛР4, H02) */

static int loop_traffic = 0;

void Platform_BringUp(void)
{
  Platform_IoInit();
  PeriphCheck_RunAll();
}

void Platform_SetLoopTraffic(int on)
{
  loop_traffic = on;
}

void Platform_Poll(void)
{
  /* Трафік ЛР1 кожні 500 мс вмикається командою «l»: він зручний для запису
   * аналізатором, але інакше заважав би читати вивід команд стенда. */
  if (loop_traffic)
  {
    /* I2C1 і SPI2 — через AO I2cBus і Flash (periph_check.c) */
    PeriphCheck_Loop();
  }
}
