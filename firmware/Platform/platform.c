/**
  ******************************************************************************
  * @file    platform.c
  * @brief   Перевірка периферії МК для App/.
  ******************************************************************************
  */
#include "board.h"
#include "periph_check.h"
#include "platform.h"
#include "platform_os.h"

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
    /* periph_check звертається до hi2c1 / hspi2 напряму через HAL — під обома м'ютексами */
    if (platform_os_lock(PLATFORM_LOCK_I2C, TBD_I2C_MUTEX_MS))
    {
      if (platform_os_lock(PLATFORM_LOCK_SPI, TBD_SPI_MUTEX_MS))
      {
        PeriphCheck_Loop();
        platform_os_unlock(PLATFORM_LOCK_SPI);
      }
      platform_os_unlock(PLATFORM_LOCK_I2C);
    }
  }
}
