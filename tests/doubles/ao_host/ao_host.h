/**
  * @file    ao_host.h
  * @brief   Зручності для тестів AO-власників поверх спільного порту tests/qp_host:
  *          пули, черги, час разом із fake_platform, очікуваний Q_onError().
  */
#ifndef AO_HOST_H
#define AO_HOST_H

#include <setjmp.h>

#include "qpc.h"

#define AO_HOST_QUEUE_MAX  64U

/* Чистий стан QF і пули подій. Викликати в setUp() до конструкторів AO. small — події
 * до 64 Б (запити, відповіді), large — LogLineEvt. */
void ao_host_reset(uint16_t small, uint16_t large);

/* QActive_start() з чергою len; статична пам'ять черги — тут */
void ao_host_start(QActive *ao, uint8_t prio, uint16_t len);

/* Виконувати AO за пріоритетом, доки є події. Повертає кількість RTC-кроків. */
unsigned ao_host_run(void);

/* ms разів: час +1 мс (fake_platform), тік QP, ao_host_run(). 1 тік = 1 мс. */
void ao_host_ms(uint32_t ms);

/* Найбільша заповненість черги від старту AO */
uint16_t ao_host_queue_peak(QActive const *ao);

/* Витік подій: скільки блоків обох пулів зараз зайнято */
unsigned ao_host_events_in_use(void);

/* platform_os_preempt_off/on (AO Flash у вікні зйомки): глибина призупинення планувальника
 * зараз і скільки разів його призупиняли. Після кроку AO глибина мусить бути 0. */
extern int      ao_host_preempt_depth;
extern unsigned ao_host_preempt_offs;

/* Q_onError() без очікування — провал тесту. Очікувана помилка:
 *   if (AO_HOST_EXPECT_ERROR()) { …код, що має впасти… ; TEST_FAIL(); }
 *   перевірити ao_host_error_module, ao_host_error_id */
extern jmp_buf     ao_host_jmp;
extern int         ao_host_expect;
extern char const *ao_host_error_module;
extern int         ao_host_error_id;
#define AO_HOST_EXPECT_ERROR()  (ao_host_expect = 1, setjmp(ao_host_jmp) == 0)

#endif /* AO_HOST_H */
