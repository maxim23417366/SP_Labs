/**
  ******************************************************************************
  * @file    cmd.c
  * @brief   Рядкові команди ЛР3–ЛР4 (I03): STATS, MEM, TASKS, QSTAT, VER, HELP.
  *
  *          ЛР5 (K06): рядки з UART збирає AO Console (line_rx.c), вона ж виконує PING, MARK,
  *          HELP і віддає CAM … — Camera, LOG ERASE / d / e / z — Storage. Cmd_Execute() Console
  *          викликає для решти, перехоплюючи printf у буфер (console_bridge.c).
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
#include "evt.h"
#include "perf.h"
#include "stats.h"

static uint32_t s_overflows;   /* рядок довший за CMD_LINE_MAX (рахує Console) */
static uint32_t s_dropped;     /* рядок відкинуто: байти UART загублено (рахує Console) */

void Cmd_Reset(void)
{
    s_overflows = 0U;
    s_dropped = 0U;
}

uint32_t Cmd_LineOverflows(void)
{
    return s_overflows;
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
    else
    {
        printf("# unknown command '%s', HELP for list\r\n", line);
    }
}
