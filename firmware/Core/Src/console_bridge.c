/**
  ******************************************************************************
  * @file    console_bridge.c
  * @brief   ЛР5 (H04): з'єднання AO Console з USART2 і задачами ЛР4 (див. console_bridge.h).
  *
  *          printf задач ЛР4: рядок збирається в uart_os.c під mUartTx і йде подією LOG_LINE.
  *          Немає місця — задача чекає по тіку, як раніше чекала місця в кільці TX.
  *
  *          Команди, яких Console не виконує сама (STATS, MEM, TASKS, CAM …, клавіші
  *          стенда), дістає задача cmd: Console кладе текст у l_cmd і чекає CMD_DONE, а
  *          cmd читає його тим самим Platform_UartGetChar(), що й раніше байти UART. Команда
  *          завжди одна, тож l_cmd має одного власника: до сповіщення — Console, після — cmd.
  *          ЛР5 (K05): CAM … — не cmd, а подія CAM_CMD до AO Camera; CMD_DONE надсилає вона.
  ******************************************************************************
  */
#include "console_bridge.h"

#include <stdio.h>
#include <string.h>

#include "ao_console.h"
#include "ao_log.h"
#include "app_tasks.h"
#include "main.h"
#include "perf.h"
#include "platform.h"
#include "platform_os.h"
#include "uart_rx.h"

static char              l_cmd[AO_LINE_TEXT + 1U];   /* текст, "\r", нуль */
static volatile uint32_t l_len;
static volatile uint32_t l_pos;
static volatile bool     l_busy;

static QEvt const l_done = QEVT_INITIALIZER(CMD_DONE_SIG);

/* ---- порт Console ------------------------------------------------------------ */

/* Обробник DMA не знайде нових половин кільця і просто ще раз викличе rx_isr() */
static void rx_kick(void)
{
    NVIC_SetPendingIRQ(DMA1_Stream5_IRQn);
}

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
    (void)snprintf(l_cmd, sizeof(l_cmd), key ? "%s" : "%s\r", cmd);
    l_pos = 0U;
    l_len = strlen(l_cmd);
    l_busy = true;
    Platform_UartRxKick();
    return true;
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
    uint32_t pos = l_pos;

    if (!l_busy || (pos >= l_len))
    {
        return PLATFORM_UART_NONE;
    }
    l_pos = pos + 1U;
    return (int)(uint8_t)l_cmd[pos];
}

void ConsoleBridge_CmdPassDone(void)
{
    if (l_busy && (l_pos >= l_len))
    {
        l_busy = false;
        QACTIVE_POST(AO_Console, &l_done, NULL);
    }
}

static const platform_uart_owner_t l_owner = { rx_isr, tx_isr, write_text, get_char };

void ConsoleBridge_Ctor(void)
{
    Console_ctor(&l_port, NULL, 0U);   /* QSTAT (I02) додається в цю таблицю */
}

void ConsoleBridge_Init(void)
{
    Platform_UartSetOwner(&l_owner);
    rx_kick();   /* байти, що прийшли під час App_Init() */
}
