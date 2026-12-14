/**
  * @file    fake_console.h
  * @brief   AO_Console для тестів інших AO: збирає рядки LOG у буфер.
  */
#ifndef FAKE_CONSOLE_H
#define FAKE_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>

#include "ao_events.h"

extern char   fake_console_text[65536];
extern size_t fake_console_len;
extern bool   fake_console_hold;   /* true — не забирати рядки (повільний UART) */

void fake_console_start(uint8_t prio, uint16_t queue_len);
void fake_console_clear(void);
/* Після fake_console_hold = false: надрукувати відкладене */
void fake_console_release(void);
bool fake_console_has(char const *text);

#endif /* FAKE_CONSOLE_H */
