/**
  * @file    ao_host.c
  * @brief   Пули, черги й очікувані помилки для тестів AO (див. ao_host.h).
  */
#include "ao_host.h"
#include "platform_os.h"

#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ao_events.h"
#include "fake_platform.h"
#include "qp_host.h"

#define POOL_MAX  64U

typedef struct
{
    alignas(max_align_t) uint8_t b[64];
} small_block_t;

typedef struct
{
    alignas(max_align_t) uint8_t b[sizeof(LogLineEvt) + 8U];
} large_block_t;

jmp_buf     ao_host_jmp;
int         ao_host_expect;
char const *ao_host_error_module;
int         ao_host_error_id;

static small_block_t s_small[POOL_MAX];
static large_block_t s_large[POOL_MAX];
static uint16_t      s_small_n;
static uint16_t      s_large_n;

static QEvtPtr  s_queue[QF_MAX_ACTIVE + 1U][AO_HOST_QUEUE_MAX];
static QSubscrList s_subscr[MAX_PUB_SIG];
static uint16_t s_queue_len[QF_MAX_ACTIVE + 1U];

Q_NORETURN Q_onError(char const * const module, int_t const id)
{
    ao_host_error_module = module;
    ao_host_error_id = (int)id;
    if (ao_host_expect != 0)
    {
        ao_host_expect = 0;
        longjmp(ao_host_jmp, 1);
    }
    printf("Q_onError: %s:%d\n", module, (int)id);
    fflush(stdout);
    abort();
}

int      ao_host_preempt_depth;
unsigned ao_host_preempt_offs;

/* platform_os.c на ПК не збирається (FreeRTOS): «планувальник» — лише лічильник */
bool platform_os_preempt_off(void)
{
    ao_host_preempt_depth++;
    ao_host_preempt_offs++;
    return true;
}

void platform_os_preempt_on(void)
{
    ao_host_preempt_depth--;
}

void ao_host_reset(uint16_t small, uint16_t large)
{
    ao_host_preempt_depth = 0;
    ao_host_preempt_offs = 0U;
    ao_host_expect = 0;
    ao_host_error_module = NULL;
    ao_host_error_id = 0;

    QpHost_Reset();
    QActive_psInit(s_subscr, Q_DIM(s_subscr));
    s_small_n = small;
    s_large_n = large;
    QF_poolInit(s_small, (uint_fast32_t)small * sizeof(s_small[0]), sizeof(s_small[0]));
    QF_poolInit(s_large, (uint_fast32_t)large * sizeof(s_large[0]), sizeof(s_large[0]));
}

void ao_host_start(QActive *ao, uint8_t prio, uint16_t len)
{
    s_queue_len[prio] = len;
    QActive_start(ao, prio, s_queue[prio], len, NULL, 0U, NULL);
}

unsigned ao_host_run(void)
{
    return (unsigned)QpHost_RunUntilIdle();
}

void ao_host_ms(uint32_t ms)
{
    while (ms-- > 0U)
    {
        fake_platform_advance_ms(1U);
        (void)QpHost_Tick(1U);
    }
}

uint16_t ao_host_queue_peak(QActive const *ao)
{
    return (uint16_t)(s_queue_len[ao->prio] + 1U - QActive_getQueueMin(ao->prio));
}

unsigned ao_host_events_in_use(void)
{
    return (unsigned)(s_small_n - QF_getPoolFree(1U)) + (unsigned)(s_large_n - QF_getPoolFree(2U));
}
