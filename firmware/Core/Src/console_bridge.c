/**
  ******************************************************************************
  * @file    console_bridge.c
  * @brief   ЛР5 (H04): з'єднання AO Console з USART2 і задачами ЛР4 (див. console_bridge.h).
  *
  *          printf коду ЛР3–ЛР4, який ще викликають AO: рядок збирається в uart_os.c під
  *          mUartTx і йде подією LOG_LINE. Немає місця — чекає по тіку, як раніше чекав місця в
  *          кільці TX.
  *
  *          ЛР5 (K06): задачі cmd немає. STATS, MEM, TASKS, QSTAT, VER (і OSCOST / TRACE
  *          вимірювальних збірок) Console виконує сама — кроком із таблиці нижче: Cmd_Execute()
  *          друкує у буфер (Platform_UartCaptureBegin/End), а Console віддає його по рядку, як
  *          відповідь будь-якої своєї команди. CAM … — подія CAM_CMD до AO Camera (K05), вона ж
  *          надсилає CMD_DONE. Клавіші стенда ЛР2 у прошивці ЛР5 не виконуються (лишились у
  *          тегах lab3, lab4); d, e, z і LOG ERASE Console віддає Storage.
  ******************************************************************************
  */
#include "console_bridge.h"

#include <stdio.h>
#include <string.h>

#include "ao_console.h"
#include "ao_log.h"
#include "app_tasks.h"
#include "cmd.h"
#include "main.h"
#include "perf.h"
#include "platform.h"
#include "platform_os.h"
#include "uart_rx.h"

/* Відповідь команди ЛР3–ЛР4: STATS ≈ 2,3 КБ на хості (test_firmware), у прошивці з DIAG усіх
 * AO — більше; не вмістилось — рядок «# output truncated» у кінці */
#define TBD_CMD_OUT_BYTES  6144U

static char   l_out[TBD_CMD_OUT_BYTES];
static size_t l_out_len;
static size_t l_out_pos;
static bool   l_out_trunc;

/* ---- порт Console ------------------------------------------------------------ */

/* Обробник DMA не знайде нових половин кільця і просто ще раз викличе rx_isr() */
static void rx_kick(void)
{
    NVIC_SetPendingIRQ(DMA1_Stream5_IRQn);
}

/* Крок команди ЛР3–ЛР4: step 0 — виконати в буфер, далі — по рядку з буфера */
static bool run_captured(char const *cmd, uint32_t step, char *out, size_t size)
{
    size_t n = 0U;

    if (step == 0U)
    {
        Platform_UartCaptureBegin(l_out, sizeof(l_out));
        Cmd_Execute(cmd);
        l_out_len = Platform_UartCaptureEnd(&l_out_trunc);
        l_out_pos = 0U;
        if (l_out_trunc)
        {
            /* Обрізаний останній рядок не друкуємо: позначка переповнення — окремим рядком */
            while ((l_out_len > 0U) && (l_out[l_out_len - 1U] != '\n'))
            {
                l_out_len--;
            }
        }
    }
    if (l_out_pos >= l_out_len)
    {
        if (l_out_trunc)
        {
            l_out_trunc = false;
            (void)snprintf(out, size, "# output truncated (>%u B)\r\n", (unsigned)(sizeof(l_out) - 1U));
            return true;
        }
        return false;
    }
    while (((l_out_pos + n) < l_out_len) && (n < (size - 1U)))
    {
        char const c = l_out[l_out_pos + n];

        out[n++] = c;
        if (c == '\n')
        {
            break;
        }
    }
    out[n] = '\0';
    l_out_pos += n;
    return true;
}

#define CMD_STEP(fn, text)                                                     \
    static bool fn(char const *args, uint32_t step, char *out, size_t size)   \
    {                                                                         \
        (void)args;                                                           \
        return run_captured((text), step, out, size);                         \
    }

CMD_STEP(step_stats, "STATS")
CMD_STEP(step_stats_raw, "STATS RAW")
CMD_STEP(step_stats_reset, "STATS RESET")
CMD_STEP(step_mem, "MEM")
CMD_STEP(step_tasks, "TASKS")
CMD_STEP(step_tasks_reset, "TASKS RESET")
CMD_STEP(step_qstat, "QSTAT")
CMD_STEP(step_qstat_reset, "QSTAT RESET")
CMD_STEP(step_ver, "VER")
CMD_STEP(step_oscost, "OSCOST CTX")
CMD_STEP(step_trace, "TRACE")

static const console_cmd_t l_cmds[] = {
    { "STATS", step_stats },          { "STATS RAW", step_stats_raw }, { "STATS RESET", step_stats_reset },
    { "MEM", step_mem },              { "TASKS", step_tasks },         { "TASKS RESET", step_tasks_reset },
    { "QSTAT", step_qstat },          { "QSTAT RESET", step_qstat_reset }, { "VER", step_ver },
    { "OSCOST CTX", step_oscost },    { "TRACE", step_trace },
};

static bool delegate(char const *cmd, bool key)
{
    /* ЛР5 (K05): CAM … виконує AO Camera — власник буфера кадру і камери. Відповідь (рядки CAM,…)
     * вона друкує сама, кінець — CMD_DONE, як і задача cmd, тож для Console різниці немає */
    if (!key && (strncmp(cmd, "CAM ", 4U) == 0))
    {
        LineEvt *l = Q_NEW_X(LineEvt, 0U, CAM_CMD_SIG);

        if (l == (LineEvt *)0)
        {
            return false;
        }
        l->kind = (uint8_t)LINE_CMD;
        (void)snprintf(l->text, sizeof(l->text), "%s", cmd);
        return QACTIVE_POST_X(AO_Camera, &l->super, 1U, (void *)0);
    }
    return false;   /* решта — «unknown command», клавіша — нічого */
}

static const console_port_t l_port = { Platform_UartTxFree, Platform_UartTxWrite, Perf_TimeUs64,
                                       rx_kick, AppTasks_LogNextLine, delegate };

/* ---- USART2 і задачі ЛР4 (uart_os.c) ------------------------------------------- */

static void rx_isr(void)
{
    BaseType_t woken = pdFALSE;

    Console_rxFromISR(UartRx_Get, &woken);
    portYIELD_FROM_ISR(woken);
}

static void tx_isr(void)
{
    BaseType_t woken = pdFALSE;

    Console_txSpaceFromISR(&woken);
    portYIELD_FROM_ISR(woken);
}

static void write_text(const char *text, size_t len)
{
    while (!AoLogText(text, len))
    {
        vTaskDelay(1U);
    }
}

static int get_char(void)
{
    return PLATFORM_UART_NONE;   /* байти UART бере лише Console (rx_isr) */
}

static const platform_uart_owner_t l_owner = { rx_isr, tx_isr, write_text, get_char };

void ConsoleBridge_Ctor(void)
{
    Console_ctor(&l_port, l_cmds, Q_DIM(l_cmds));
}

void ConsoleBridge_Init(void)
{
    Platform_UartSetOwner(&l_owner);
    rx_kick();   /* байти, що прийшли під час App_Init() */
}
