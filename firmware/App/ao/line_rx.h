/**
  ******************************************************************************
  * @file    line_rx.h
  * @brief   ЛР5: байти UART → готова команда. Без QP і заліза; правила — cmd.c (ЛР3).
  *
  *          Рядок з великої латинської літери накопичується до '\r' або '\n'; будь-який
  *          інший символ — однолітерна команда стенда. Після втрати байтів
  *          (PLATFORM_UART_LOST) усе до кінця рядка відкидається.
  ******************************************************************************
  */
#ifndef LINE_RX_H
#define LINE_RX_H

#include <stdbool.h>
#include <stddef.h>

#include "ao_events.h"

typedef struct
{
    char   text[AO_LINE_TEXT];
    size_t len;
    bool   active;
    bool   overflow;
    bool   skip;
} line_rx_t;

/* c — результат Platform_UartGetChar(): байт або PLATFORM_UART_LOST. true — команда
 * готова: *kind і rx->text (з нулем у кінці) дійсні до наступного виклику. */
bool LineRx_feed(line_rx_t *rx, int c, line_kind_t *kind);

#endif /* LINE_RX_H */
