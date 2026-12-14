/**
  ******************************************************************************
  * @file    line_rx.c
  * @brief   ЛР5: байти UART → готова команда (див. line_rx.h).
  ******************************************************************************
  */
#include "line_rx.h"

#include "platform.h"

bool LineRx_feed(line_rx_t *rx, int c, line_kind_t *kind)
{
    bool eol = (c == '\r') || (c == '\n');

    if (c == PLATFORM_UART_LOST)
    {
        rx->active = false;
        rx->skip = true;
        return false;
    }
    if (rx->skip)
    {
        if (!eol)
        {
            return false;
        }
        rx->skip = false;
        rx->text[0] = '\0';
        *kind = LINE_RX_LOST;
        return true;
    }
    if (!rx->active)
    {
        if (eol)
        {
            return false;
        }
        rx->len = 0U;
        rx->text[rx->len++] = (char)c;
        if ((c < 'A') || (c > 'Z'))
        {
            rx->text[rx->len] = '\0';
            *kind = LINE_KEY;
            return true;
        }
        rx->active = true;
        rx->overflow = false;
        return false;
    }
    if (eol)
    {
        rx->text[rx->len] = '\0';
        rx->active = false;
        *kind = rx->overflow ? LINE_TOO_LONG : LINE_CMD;
        return true;
    }
    if (rx->len < sizeof(rx->text) - 1U)
    {
        rx->text[rx->len++] = (char)c;
    }
    else
    {
        rx->overflow = true;
    }
    return false;
}
