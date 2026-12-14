/**
  ******************************************************************************
  * @file    ao_log.h
  * @brief   ЛР5: рядок логу від будь-якого AO — подія LOG до Console.
  *
  *          У текст UART пише лише Console, тому printf з інших AO заборонено.
  *          AoLog() ніколи не чекає: якщо у пулі лишилось менше AO_LOG_POOL_MARGIN
  *          блоків або в черзі Console менше AO_LOG_QUEUE_MARGIN місць, рядок не
  *          приймається, повертається false і росте лічильник.
  *
  *          Хто не має права губити рядки (журнал у Storage), за false повторює
  *          спробу зі свого стану за часовою подією; решті досить лічильника.
  ******************************************************************************
  */
#ifndef AO_LOG_H
#define AO_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef AO_LOG_POOL_MARGIN
#define AO_LOG_POOL_MARGIN   1U
#endif
#ifndef AO_LOG_QUEUE_MARGIN
#define AO_LOG_QUEUE_MARGIN  7U   /* місця в черзі Console для LINE, TX_SPACE і п'яти службових */
#endif

__attribute__((format(printf, 1, 2)))
bool     AoLog(char const *fmt, ...);

/* Готовий текст до AO_LOG_TEXT - 1 байтів, не обов'язково цілий рядок (printf задач ЛР4) */
bool     AoLogText(char const *text, size_t len);

/* Мітка часу «EVT t_us=<t> name=<name>[_<arg>]» (evt.h); arg = EVT_NOARG — без числа */
bool     AoLogEvt(uint64_t t_us, char const *name, uint32_t arg);

uint32_t AoLog_Rejected(void);    /* скільки разів рядок не прийнято */

#endif /* AO_LOG_H */
