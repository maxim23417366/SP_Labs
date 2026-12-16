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

void Platform_BringUp(void)
{
  Platform_IoInit();
  PeriphCheck_RunAll();
}
