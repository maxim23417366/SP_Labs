/**
  ******************************************************************************
  * @file    frame_export.c
  * @brief   ЛР3 (I08): експорт кадру порціями — один рядок за прохід задачі uart.
  ******************************************************************************
  */
#include "frame_export.h"

#include <stdio.h>

#include "app_config.h"
#include "app_os.h"
#include "crc32.h"
#include "evt.h"
#include "smartlock_hooks.h"

static const uint8_t *s_data;
static uint32_t       s_len;
static uint32_t       s_off;
static uint32_t       s_event;
static uint32_t       s_crc;
static uint32_t       s_lines;
static bool           s_busy;

int FrameExport_FormatChunk(char *buf, size_t size, uint32_t off, const uint8_t *p, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    int len;

    if ((buf == NULL) || (p == NULL))
    {
        return -1;
    }
    len = snprintf(buf, size, "FRM off=%lu d=", (unsigned long)off);
    if ((len < 0) || (((size_t)len + (2U * n)) >= size))
    {
        return -1;
    }
    for (size_t i = 0U; i < n; i++)
    {
        buf[len++] = hex[p[i] >> 4];
        buf[len++] = hex[p[i] & 0x0FU];
    }
    buf[len] = '\0';
    return len;
}

bool FrameExport_Start(const uint8_t *pixels, uint32_t len, uint32_t event_id)
{
    return FrameExport_StartEx(pixels, len, event_id, (uint16_t)CAMERA_WIDTH, (uint16_t)CAMERA_HEIGHT, false);
}

bool FrameExport_StartEx(const uint8_t *pixels, uint32_t len, uint32_t event_id, uint16_t w,
                         uint16_t h, bool skip)
{
    char line[96];

    if (!FrameExport_Begin(pixels, len, event_id, w, h, skip, line, sizeof(line)))
    {
        return false;
    }
    printf("%s\r\n", line);
    return true;
}

bool FrameExport_Begin(const uint8_t *pixels, uint32_t len, uint32_t event_id, uint16_t w,
                       uint16_t h, bool skip, char *out, size_t size)
{
    if (s_busy || (pixels == NULL) || (len == 0U) || (out == NULL))
    {
        return false;
    }
    s_data  = pixels;
    s_len   = len;
    s_off   = 0U;
    s_event = event_id;
    s_lines = 0U;
    s_crc   = crc32_compute(pixels, len);
    s_busy  = true;
    Evt_LogArg("export_start", event_id);
    (void)snprintf(out, size, "FRAME_BEGIN id=%lu seq=0 w=%u h=%u fmt=RGB565 len=%lu crc32=%08lX chunk=%u%s",
                   (unsigned long)event_id, (unsigned)w, (unsigned)h, (unsigned long)len,
                   (unsigned long)s_crc, (unsigned)FRAME_EXPORT_CHUNK, skip ? " skip=2" : "");
    return true;
}

bool FrameExport_NextLine(char *out, size_t size)
{
    if (!s_busy)
    {
        return false;
    }
    if (s_off < s_len)
    {
        uint32_t n = s_len - s_off;

        if (n > FRAME_EXPORT_CHUNK)
        {
            n = FRAME_EXPORT_CHUNK;
        }
        (void)FrameExport_FormatChunk(out, size, s_off, &s_data[s_off], n);
        s_off += n;
        s_lines++;
        return true;
    }

    (void)snprintf(out, size, "FRAME_END id=%lu len=%lu crc32=%08lX lines=%lu", (unsigned long)s_event,
                   (unsigned long)s_len, (unsigned long)s_crc, (unsigned long)s_lines);
    Evt_LogArg("export_done", s_event);
    s_busy = false;
    /* K04: кадр тривоги міг чекати кінця експорту (буфер зайнятий) — розбудити camera */
    if (SmartLock_CameraPending())
    {
        App_OsWake(APP_TASK_CAMERA);
    }
    return true;
}

bool FrameExport_Step(void)
{
    char line[24U + (2U * FRAME_EXPORT_CHUNK)];

    if (!FrameExport_NextLine(line, sizeof(line)))
    {
        return false;
    }
    printf("%s\r\n", line);
    return true;
}

bool FrameExport_Busy(void)
{
    return s_busy;
}

void FrameExport_Abort(void)
{
    s_busy = false;
}
