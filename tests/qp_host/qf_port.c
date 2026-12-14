/**
  ******************************************************************************
  * @file    qf_port.c
  * @brief   ЛР5 (K02): хостовий тестовий порт QP/C 8.1.6 (qp_port.h цього каталогу).
  *          За зразком ports/posix-qv/qf_port.c, без pthread і сигналів: цикл подій і тік
  *          крутить тест (qp_host.h).
  ******************************************************************************
  */
#define QP_IMPL
#include "qp_port.h"
#include "qp_pkg.h"
#include "qsafe.h"
#include "qp_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Q_DEFINE_THIS_MODULE("qf_port")

QPSet QF_readySet_;

static int_t l_critNest;

void QF_enterCriticalSection_(void)
{
    Q_ASSERT_INCRIT(110, l_critNest == 0);   /* без вкладення, як у posix-qv */
    ++l_critNest;
}

void QF_leaveCriticalSection_(void)
{
    Q_ASSERT_INCRIT(111, l_critNest == 1);
    --l_critNest;
}

void QF_INIT_CFGCHK_(void)
{
    QPSet_setEmpty(&QF_readySet_);
#if (QF_MAX_TICK_RATE > 0U)
    QTimeEvt_init();
#endif
}

void QpHost_Reset(void)
{
    /* Між тестами — чистий фреймворк: реєстр AO (інакше qf_qact 110 на тому самому
     * пріоритеті), пули, таблиця підписників, списки часових подій */
    l_critNest = 0;
    memset(QActive_registry_, 0, sizeof(QActive_registry_));
    memset(&QF_priv_, 0, sizeof(QF_priv_));
    QActive_subscrList_   = (QSubscrList *)0;
    QActive_maxPubSignal_ = 0;
    memset(QTimeEvt_timeEvtHead_, 0, sizeof(QTimeEvt_timeEvtHead_));
    QF_init();
}

/* AO, що безкінечно надсилає подію собі, інакше завісив би тест — ліміт кроків за виклик */
#define QP_HOST_MAX_STEPS  100000U

uint32_t QpHost_RunUntilIdle(void)
{
    uint32_t n = 0U;

    while (QPSet_notEmpty(&QF_readySet_))
    {
        Q_ASSERT_ID(321, n < QP_HOST_MAX_STEPS);

        uint_fast8_t const p = QPSet_findMax(&QF_readySet_);
        QActive * const    a = QActive_registry_[p];

        Q_ASSERT_ID(320, a != (QActive *)0);

        QEvt const * const e = QActive_get_(a);
        QASM_DISPATCH(a, e, a->prio);
#if (QF_MAX_EPOOL > 0U)
        QF_gc(e);
#endif
        if (a->eQueue.frontEvt.e == (QEvt *)0)
        {
            QPSet_remove(&QF_readySet_, p);
        }
        n++;
    }
    return n;
}

uint32_t QpHost_Tick(uint32_t n)
{
    uint32_t done = 0U;

    while (n-- > 0U)
    {
        QTIMEEVT_TICK_X(0U, (void *)0);
        done += QpHost_RunUntilIdle();
    }
    return done;
}

int_t QF_run(void)
{
    QF_onStartup();
    (void)QpHost_RunUntilIdle();
    QF_onCleanup();
    return 0;
}

void QF_stop(void)
{
}

void QF_onStartup(void)
{
}

void QF_onCleanup(void)
{
}

void QActive_start(QActive * const me,
                   QPrioSpec const prioSpec,
                   QEvtPtr * const qSto, uint_fast16_t const qLen,
                   void * const stkSto, uint_fast16_t const stkSize,
                   void const * const par)
{
    Q_UNUSED_PAR(stkSto);   /* стек задачі AO є лише в прошивці */
    Q_UNUSED_PAR(stkSize);

    QEQueue_init(&me->eQueue, qSto, qLen);
    me->prio  = (uint8_t)(prioSpec & 0xFFU);
    me->pthre = 0U;
    QActive_register_(me);

    QASM_INIT(me, par, me->prio);
}

void QActive_setAttr(QActive * const me, uint32_t attr1, void const * attr2)
{
    Q_UNUSED_PAR(me);
    Q_UNUSED_PAR(attr1);
    Q_UNUSED_PAR(attr2);
}

/* Слабка: ao_host.c (тести AO-власників) підміняє її, щоб перевіряти очікувані помилки */
__attribute__((weak)) Q_NORETURN Q_onError(char const * const module, int_t const id)
{
    fprintf(stderr, "Q_onError module=%s id=%d\n", (module != NULL) ? module : "?", (int)id);
    abort();
}
