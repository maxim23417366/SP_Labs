/**
  ******************************************************************************
  * @file    cmd.c
  * @brief   Накопичення і розбір рядкових команд ЛР3 (I03).
  ******************************************************************************
  */
#include "cmd.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_os.h"
#include "app_config.h"
#include "app_tasks.h"
#include "cam_test.h"
#include "evt.h"
#include "perf.h"
#include "stats.h"
#include "storage.h"

static char     s_line[CMD_LINE_MAX];
static size_t   s_len;
static bool     s_active;
static bool     s_overflow;
static uint32_t s_overflows;
static bool     s_skip;        /* після втрати байтів — відкинути все до кінця рядка */
static uint32_t s_dropped;

void Cmd_Reset(void)
{
    s_len = 0U;
    s_active = false;
    s_overflow = false;
    s_overflows = 0U;
    s_skip = false;
    s_dropped = 0U;
}

uint32_t Cmd_LineOverflows(void)
{
    return s_overflows;
}

/* Байти загублено (PLATFORM_UART_LOST): рядок, що зараз набирається, і будь-який
 * рядок, у який могли входити загублені байти, не виконується — інакше «PING 12»
 * без «2» стала б «PING 1», а «MARK 2» без '\r' злиплася б з наступною командою */
void Cmd_RxLost(void)
{
    s_active = false;
    s_len = 0U;
    s_skip = true;
}

uint32_t Cmd_Dropped(void)
{
    return s_dropped;
}

void Cmd_CountOverflow(void)
{
    s_overflows++;
}

void Cmd_CountDropped(void)
{
    s_dropped++;
}

const char *Cmd_HelpLine(uint32_t n)
{
    static const char *const text[] = {
        "# LR3: STATS [RAW|RESET] | MEM | PING <n> | MARK <n> | VER | HELP",
        "#      LR4: TASKS [RESET] (CPU by task since reset) | MEM also prints STACK task= / OSHEAP",
        "#      LR5: QSTAT [RESET] (AO queues max_used, defer/pool min_free, LOST lines/logs)",
        "#      LR4 measurement builds: OSCOST CTX (SL_OS_COST=1) | TRACE (SL_RTOS_TRACE=1)",
        "#      LOG ERASE (journal W25Q64)",
        "#      CAM TEST (OV7670: init + 1 frame QQVGA RGB565) | CAM REG <hex> [<hex>]",
        "#      CAM PATTERN (test frame) | CAM EXPORT (last frame -> PC, tools/frame_decode.py)",
        "#      CAM LOAD <frame_id> (frame from W25Q64 -> buffer, then CAM EXPORT)",
    };

    return (n < (sizeof(text) / sizeof(text[0]))) ? text[n] : NULL;
}

static void help(void)
{
    const char *text;

    for (uint32_t i = 0U; (text = Cmd_HelpLine(i)) != NULL; i++)
    {
        printf("%s\r\n", text);
    }
}

void Cmd_Execute(const char *line)
{
    if (strcmp(line, "STATS") == 0)
    {
        Stats_Print(false);
    }
    else if (strcmp(line, "STATS RAW") == 0)
    {
        Stats_Print(true);
    }
    else if (strcmp(line, "STATS RESET") == 0)
    {
        Stats_Reset();
        Evt_Log("stats_reset");
        printf("STATS,reset\r\n");
    }
    else if (strcmp(line, "MEM") == 0)
    {
        AppTasks_PrintMem();
        App_OsPrintMem();   /* ЛР4 (M01): стек кожної задачі і heap ОС; без ОС — нічого */
    }
    else if (strncmp(line, "PING ", 5U) == 0)
    {
        char t_us[21];
        unsigned long n = strtoul(&line[5], NULL, 10);

        (void)Perf_FormatU64(t_us, sizeof(t_us), Perf_TimeUs64());
        printf("PONG seq=%lu t_us=%s\r\n", n, t_us);
    }
    else if (strncmp(line, "MARK ", 5U) == 0)
    {
        Evt_LogArg("mark", (uint32_t)strtoul(&line[5], NULL, 10));
    }
    else if (App_OsTasksCommand(line))
    {
        /* ЛР4 (M01): TASKS / TASKS RESET — час CPU задач (Core/Src/os_metrics.c) */
    }
    else if (App_OsQstatCommand(line))
    {
        /* ЛР5 (I02): QSTAT / QSTAT RESET — черги AO, відкладені, пули, втрати (Core/Src/qp_metrics.c) */
    }
    else if (App_OsCostCommand(line))
    {
        /* ЛР4 (M02): OSCOST CTX / TRACE — вартість ОС і трасування (Core/Src/os_cost.c) */
    }
    else if (strcmp(line, "VER") == 0)
    {
        App_PrintBuild();   /* I10: git-хеш збірки, що зараз у платі */
    }
    else if (strcmp(line, "HELP") == 0)
    {
        help();
    }
    else if (CamTest_LineCommand(line))
    {
        /* I07: камера OV7670 — init і один кадр (cam_test.c) */
    }
    else if (Storage_LineCommand(line))
    {
        /* журнал W25Q64: LOG ERASE (storage.c) */
    }
    else
    {
        printf("# unknown command '%s', HELP for list\r\n", line);
    }
}

int Cmd_Feed(int c)
{
    if (s_skip)
    {
        if ((c == '\r') || (c == '\n'))
        {
            s_skip = false;
            s_dropped++;
            printf("ERR,cmd=dropped,reason=rx_lost\r\n");   /* ПК бачить відповідь і може повторити */
        }
        return 1;
    }
    if (!s_active)
    {
        if ((c < 'A') || (c > 'Z'))
        {
            return 0;
        }
        s_active = true;
        s_overflow = false;
        s_len = 0U;
    }

    if ((c == '\r') || (c == '\n'))
    {
        s_line[s_len] = '\0';
        s_active = false;
        if (s_overflow)
        {
            printf("# command too long (>%u)\r\n", (unsigned)(CMD_LINE_MAX - 1U));
        }
        else
        {
            Evt_Log("uart_cmd_rx");
            Cmd_Execute(s_line);
            Evt_Log("uart_cmd_tx");
        }
        return 1;
    }

    if (s_len < CMD_LINE_MAX - 1U)
    {
        s_line[s_len++] = (char)c;
    }
    else if (!s_overflow)
    {
        s_overflow = true;
        s_overflows++;
    }
    return 1;
}
