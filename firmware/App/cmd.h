/**
  ******************************************************************************
  * @file    cmd.h
  * @brief   ЛР3 (I03): рядкові команди UART. ЛР5 (K06): рядки приймає і виконує AO Console
  *          (line_rx.c, ao_console.c); тут — команди ЛР3–ЛР4, які Console виконує через
  *          Cmd_Execute(), лічильники для STATS і текст HELP.
  *
  *            STATS | STATS RAW | STATS RESET   — метрики (stats.h)
  *            MEM                               — стек і heap
  *            TASKS [RESET], QSTAT [RESET], VER — ЛР4–ЛР5
  *            PING <n>, MARK <n>, HELP          — виконує сама Console
  *
  *          Клавіші стенда ЛР2 (малі літери, цифри, '?') у прошивці ЛР5 не виконуються —
  *          вони є в тегах lab3, lab4; d, e, z і LOG ERASE Console віддає AO Storage.
  ******************************************************************************
  */
#ifndef CMD_H
#define CMD_H

#include <stdint.h>

/* Виконати готовий рядок (без '\r\n'); відповідь — printf */
void     Cmd_Execute(const char *line);

void     Cmd_Reset(void);
uint32_t Cmd_LineOverflows(void);
uint32_t Cmd_Dropped(void);       /* рядків, відкинутих через загублені байти UART */

/* AO Console приймає рядки сама, а лічильники STATS і текст HELP — спільні з cmd.c */
void        Cmd_CountOverflow(void);
void        Cmd_CountDropped(void);
const char *Cmd_HelpLine(uint32_t n);   /* без "\r\n"; NULL — рядків більше немає */

#endif /* CMD_H */
