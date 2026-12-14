/**
  ******************************************************************************
  * @file    qp_host.h
  * @brief   ЛР5 (K02): керування хостовим портом QP/C з тестів — тест сам крутить
  *          цикл подій і тік, тож порядок кроків AO детермінований.
  *
  *          Типовий тест AO:
  *            QpHost_Reset();                       — setUp: QF_init(), лічильники
  *            X_ctor(); QActive_start(...);         — початковий перехід
  *            QACTIVE_POST(AO_X, &evt, NULL);       — подія
  *            QpHost_RunUntilIdle();                — усі RTC-кроки за пріоритетом
  *            QpHost_Tick(n);                       — n тіків часових подій + кроки
  *          Q_onError у тесті друкує модуль і номер перевірки та завершує бінарник
  *          (abort): тест, що натрапив на порушення контракту QP, падає явно.
  ******************************************************************************
  */
#ifndef QP_HOST_H
#define QP_HOST_H

#include "qpc.h"

#include <stdint.h>

void     QpHost_Reset(void);
uint32_t QpHost_RunUntilIdle(void);   /* скільки подій оброблено */
uint32_t QpHost_Tick(uint32_t n);     /* n тіків (QTIMEEVT_TICK_X), після кожного RunUntilIdle */

#endif /* QP_HOST_H */
