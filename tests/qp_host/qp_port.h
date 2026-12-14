/**
  ******************************************************************************
  * @file    qp_port.h
  * @brief   ЛР5 (K02): порт QP/C 8.1.6 для хостових тестів — один потік, без ОС і
  *          без pthread. Основа — ports/posix-qv з QP/C (QEQueue, QMPool, готовність
  *          за QPSet), але цикл подій тест крутить сам: QpHost_RunUntilIdle() і
  *          QpHost_Tick() (qp_host.h). Прошивка цим портом не збирається: там
  *          ports/freertos (firmware.mk).
  *
  *          Окремий каталог, а не ports/posix-qv: його qp_port.h включає <pthread.h> →
  *          <sched.h>, а -I../firmware/App підставив би замість нього App/sched.h.
  ******************************************************************************
  */
#ifndef QP_PORT_H_
#define QP_PORT_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "qp_config.h"   /* конфігурація застосунку: firmware/App/qp_config.h */

#define Q_NORETURN              _Noreturn void
#define Q_ASSERT_STATIC(expr_)  _Static_assert((expr_), "QP static assert")

/* Черга AO — рідна черга QP (у прошивці — черга FreeRTOS) */
#define QACTIVE_EQUEUE_TYPE  QEQueue

/* Один потік: критичні секції порожні, але вкладеність перевіряється (як у posix-qv) */
#define QF_CRIT_STAT
#define QF_CRIT_ENTRY()      QF_enterCriticalSection_()
#define QF_CRIT_EXIT()       QF_leaveCriticalSection_()
#define QF_CRIT_EST()        QF_enterCriticalSection_()

void QF_enterCriticalSection_(void);
void QF_leaveCriticalSection_(void);

/* Атрибут імені задачі AO, як у ports/freertos (QActive_setAttr з TASK_NAME_ATTR) */
enum QpHostAttr
{
    TASK_NAME_ATTR
};

#include "qequeue.h"
#include "qmpool.h"
#include "qp.h"

typedef long BaseType_t;   /* у прошивці — з FreeRTOS.h */
#define pdFALSE  0L

/* Варіанти для ISR — з тими самими аргументами, що в ports/freertos; потік тут один */
#define QACTIVE_POST_FROM_ISR(me_, e_, woken_, sender_) \
    ((void)(woken_), QACTIVE_POST((me_), (e_), (sender_)))
#define QACTIVE_POST_X_FROM_ISR(me_, e_, margin_, woken_, sender_) \
    ((void)(woken_), QACTIVE_POST_X((me_), (e_), (margin_), (sender_)))
#define Q_NEW_FROM_ISR(evtT_, sig_)  Q_NEW(evtT_, (sig_))
#define Q_NEW_X_FROM_ISR(e_, evtT_, margin_, sig_) \
    ((e_) = Q_NEW_X(evtT_, (margin_), (sig_)))

#ifdef QP_IMPL

#define QF_SCHED_STAT_
#define QF_SCHED_LOCK_(dummy) ((void)0)
#define QF_SCHED_UNLOCK_()    ((void)0)

#define QACTIVE_EQUEUE_WAIT_(me_)   ((void)0)
#define QACTIVE_EQUEUE_SIGNAL_(me_) QPSet_insert(&QF_readySet_, (me_)->prio)

#define QF_EPOOL_TYPE_  QMPool
#define QF_EPOOL_INIT_(p_, poolSto_, poolSize_, evtSize_) \
            (QMPool_init(&(p_), (poolSto_), (poolSize_), (evtSize_)))
#define QF_EPOOL_EVENT_SIZE_(p_)  (QMPool_getBlockSize(&(p_)))
#define QF_EPOOL_GET_(p_, e_, m_, qsId_) \
            ((e_) = (QEvt *)QMPool_get(&(p_), (m_), (qsId_)))
#define QF_EPOOL_PUT_(p_, e_, qsId_) (QMPool_put(&(p_), (e_), (qsId_)))
#define QF_EPOOL_USE_(ePool_)   (QMPool_getUse(ePool_))
#define QF_EPOOL_FREE_(ePool_)  ((uint16_t)(ePool_)->nFree)
#define QF_EPOOL_MIN_(ePool_)   ((uint16_t)(ePool_)->nMin)

extern QPSet QF_readySet_;

#endif /* QP_IMPL */

#endif /* QP_PORT_H_ */
