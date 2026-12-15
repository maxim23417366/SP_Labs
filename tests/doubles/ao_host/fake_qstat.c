/**
  ******************************************************************************
  * @file    fake_qstat.c
  * @brief   ЛР5 (I02): у хостових тестах QSTAT немає — реєстрація черги відкладених
  *          подій (ao.h, сильна версія — firmware/Core/Src/qp_metrics.c) нічого не робить.
  ******************************************************************************
  */
#include "ao.h"

void BSP_traceDefer(char const * const name, QEQueue const * const q)
{
    (void)name;
    (void)q;
}
