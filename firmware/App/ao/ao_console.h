/**
  ******************************************************************************
  * @file    ao_console.h
  * @brief   ЛР5: AO Console — власник USART2 (замість задач cmd, logger і mUartTx ЛР4).
  *
  *          Прийом: DMA і IDLE → Console_rxFromISR() складає команду в ISR і надсилає
  *          готову подію LINE. Вивід: рядки LOG від усіх AO і відповіді команд лягають
  *          у кільце TX (uart_tx.c, відправляє переривання TXE). Немає місця — Console
  *          не чекає, а переходить у стан і продовжує за подією TX_SPACE:
  *
  *            ready     виконує LINE;
  *            printing  виводить багаторядкову відповідь команди, по кілька рядків за крок;
  *            delegated команду CAM … виконує AO Camera (власник камери й буфера кадру): свої
  *                      рядки CAM,… вона друкує сама, кінець — CMD_DONE від Camera, а нові
  *                      команди тим часом чекають, тож відповіді не перемішуються.
  *
  *          Рядки LOG_LINE друкуються в кожному стані. Не вліз у кільце — чекає в held, а новіші — у
  *          своїй черзі відкладених; команди LINE, що прийшли під час роботи, — в окремій. Одна
  *          спільна черга дала б тупик: рядки виконуваної команди стали б за новою командою.
  *
  *          Фонові рядки (колишня logger: EVT, LOAD, STACK / HEAP, кадр CAM EXPORT) Console
  *          бере сама за часовою подією LOG_POLL.
  *
  *          Переповнення (методичка §9.3, сценарій 4) — вибір для кожного сигналу:
  *            LINE      не губиться: готовий рядок чекає в ISR-частині, решта байтів — у
  *                      DMA-кільці (4 КБ), Console просить продовжити (rx_kick). Переповнилось
  *                      саме кільце — втрата з лічильником і рядком ERR,cmd=dropped, як у ЛР4:
  *                      потік з ПК не має перезапускати замок;
  *            LOG_LINE  не приймається, відправник бачить false (ao_log.h): журнал у Storage
  *                      повторює спробу, задачі ЛР4 чекають, решта — лічильник;
  *            TX_SPACE  зайвий не потрібен, втрату покриває часова подія LOG_POLL.
  *          Q_onError — лише для запитів до власників: там переповнення означає помилку
  *          проєктування черг.
  ******************************************************************************
  */
#ifndef AO_CONSOLE_H
#define AO_CONSOLE_H

#include "ao_events.h"

#ifndef TBD_CONSOLE_LOG_POLL_MS
#define TBD_CONSOLE_LOG_POLL_MS  10U   /* як період logger у ЛР4 */
#endif
#define CONSOLE_LINES_PER_STEP   4U    /* рядків відповіді за один RTC-крок */
#define CONSOLE_DEFER_LEN        32U   /* ≥ блоків LogLineEvt у пулі */
#define CONSOLE_DEFER_LINES      16U   /* ≥ блоків LineEvt у пулі */
#ifndef CONSOLE_LINE_POOL_MARGIN
#define CONSOLE_LINE_POOL_MARGIN 1U    /* LINE має власний пул (bsp.c) */
#endif
/* Місця в черзі, які завжди вільні для подій без запасу (інакше Q_onError): часова
 * LOG_POLL, власна PRINT, CMD_DONE і два QActive_recall() (рядок логу й команда) */
#define CONSOLE_QUEUE_RESERVE     5U
#define CONSOLE_LINE_QUEUE_MARGIN (CONSOLE_QUEUE_RESERVE + 1U)   /* і ще місце для TX_SPACE */

/* Кільце TX без очікування (Platform_UartTxFree / Platform_UartTxWrite) */
typedef struct
{
    uint32_t (*tx_free)(void);
    void     (*tx_write)(char const *text, size_t len);
    uint64_t (*time_us)(void);         /* Perf_TimeUs64(): PONG */
    void     (*rx_kick)(void);         /* викликати обробник RX ще раз: там чекає рядок. NULL — не треба */
    bool     (*background)(char *out, size_t size);   /* наступний фоновий рядок без "\r\n"; NULL — немає */
    bool     (*delegate)(char const *cmd, bool key);  /* доручити cmd; потім прийде CMD_DONE. NULL — нікому */
} console_port_t;

/* Відповідь команди — по рядку за виклик: step = 0, 1, 2, … Рядок з "\r\n" — у out.
 * false — рядків більше немає. args — текст після імені. Функція не чекає і не друкує. */
typedef bool (*console_step_t)(char const *args, uint32_t step, char *out, size_t size);

/* name = "STATS RESET" — точний збіг; "PING " з пробілом у кінці — команда з аргументом;
 * один символ — клавіша стенда. Перевіряються по порядку. */
typedef struct
{
    char const    *name;
    console_step_t step;
} console_cmd_t;

typedef struct
{
    uint32_t lines;          /* виконано команд */
    uint32_t lines_held;     /* скільки разів LINE чекав місця в пулі або черзі */
    uint32_t lines_lost;     /* черга відкладених повна (має бути 0) */
    uint32_t logs;           /* надруковано рядків LOG */
    uint32_t logs_lost;      /* черга відкладених повна (має бути 0) */
    uint32_t drains;         /* скільки разів вивід чекав місця в кільці */
} console_stats_t;

/* cmds — команди інших модулів (STATS, MEM, VER, HELP, QSTAT; CAM … — через delegate). Вбудовані: PING і
 * команди журналу d, e, z, LOG ERASE — події до Storage. */
void Console_ctor(const console_port_t *port, const console_cmd_t *cmds, size_t n_cmds);

/* З обробників DMA (HT, TC) і USART2 (IDLE): забрати байти з get(), поки є, і надіслати
 * готові команди. Наприкінці ISR — portYIELD_FROM_ISR(*woken). */
void Console_rxFromISR(int (*get)(void), BaseType_t *woken);

/* З обробника USART2, коли UartTx_Irq() повернула true */
void Console_txSpaceFromISR(BaseType_t *woken);

/* Лише для діагностики (QSTAT, тести) */
void Console_stats(console_stats_t *out);

#endif /* AO_CONSOLE_H */
