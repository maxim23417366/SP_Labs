/**
  ******************************************************************************
  * @file    ao_events.h
  * @brief   ЛР5: сигнали й події AO-власників (I2cBus, Flash, Storage, Console, Env).
  *
  *          Сигнали, пріоритети й вказівники на AO — в ao.h; тут лише типи подій.
  *
  *          Протокол запит / відповідь однаковий для всіх власників:
  *            - запит несе replyTo (кому відповісти) і tag (будь-яке число клієнта);
  *            - власник ЗАВЖДИ відповідає рівно однією подією з тим самим tag, і в
  *              стані fault теж (одразу, з помилкою), тож клієнт не чекає вічно;
  *            - клієнт тримає не більше одного запиту до одного власника. Тому черга
  *              власника завдовжки «кількість клієнтів + часова подія» не переповниться.
  ******************************************************************************
  */
#ifndef AO_EVENTS_H
#define AO_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

#include "ao.h"

#include "dev_bus.h"
#include "sl_journal.h"

/* «Не менше ніж ms»: перший тік може прийти одразу після запуску часової події.
 * MS() — в ao.h, іде за тіком збірки */
#define MS_MIN(ms_)          (MS(ms_) + 1U)

/* ---- I2cBus ------------------------------------------------------------------- */

#define BUS_WR_MAX   8U    /* найдовший запис клієнта (регістр + дані); SCCB — 2 */
#define BUS_RD_MAX   22U   /* найдовше читання: калібрування BMP180; MPU-6050 — 14 */

typedef enum
{
    BUS_OP_WRITE = 0,      /* START, addr+W, data[0..len-1], STOP (і запис SCCB) */
    BUS_OP_READ_REG,       /* START, addr+W, reg, повторний START, addr+R, len байтів, STOP */
    BUS_OP_SCCB_READ,      /* OV7670: номер регістра і читання байта — дві транзакції зі STOP */
    BUS_OP_PROBE           /* START, addr+W, STOP: чи є пристрій; немає — DEV_ERR_NACK */
} bus_op_t;

typedef struct
{
    QEvt     super;
    QActive *replyTo;
    uint16_t tag;
    uint8_t  op;                  /* bus_op_t */
    uint8_t  addr7;
    uint8_t  reg;                 /* READ_REG, SCCB_READ */
    uint8_t  len;                 /* байтів запису або читання */
    uint8_t  data[BUS_WR_MAX];    /* WRITE */
} BusReqEvt;

typedef struct
{
    QEvt         super;
    uint16_t     tag;
    uint8_t      len;             /* прочитано байтів; 0 — запис або помилка */
    dev_status_t st;
    uint8_t      data[BUS_RD_MAX];
} BusDoneEvt;

/* ---- Flash --------------------------------------------------------------------- */

typedef enum
{
    FLASH_OP_READ = 0,
    FLASH_OP_PROGRAM,      /* у межах сторінки 256 Б; відповідь — коли запис РОЗПОЧАТО */
    FLASH_OP_ERASE,        /* сектор 4 КБ; відповідь — коли стирання РОЗПОЧАТО */
    FLASH_OP_STATUS,       /* лише дізнатись busy */
    FLASH_OP_JEDEC         /* buf[0..2] — JEDEC ID */
} flash_op_t;

/* buf належить клієнту, але між FLASH_REQ і FLASH_DONE ним користується лише Flash:
 * клієнт його не читає і не змінює. Так сторінка не копіюється в подію. */
typedef struct
{
    QEvt     super;
    QActive *replyTo;
    uint8_t *buf;
    uint32_t addr;
    uint16_t len;
    uint16_t tag;
    uint8_t  op;           /* flash_op_t */
} FlashReqEvt;

/* busy = true: мікросхема ще програмує або стирає (запит цього чи іншого клієнта),
 * запит НЕ виконано — повторити пізніше з власного стану опитування (flash_client.h) */
typedef struct
{
    QEvt         super;
    uint16_t     tag;
    bool         busy;
    dev_status_t st;
} FlashDoneEvt;

/* ---- Storage -------------------------------------------------------------------- */

/* rec.seq не заповнюється: номер видає лише Storage */
typedef struct
{
    QEvt         super;
    QActive     *replyTo;         /* NULL — відповідь не потрібна */
    uint16_t     tag;
    sl_log_rec_t rec;
} LogEvt;

/* Приходить одразу після прийняття, ДО запису у Flash (qp-design.md §4.4): тривозі номер
 * потрібен для запиту кадру. Результат запису — у рядку EVT (flash=ok|err). */
typedef struct
{
    QEvt     super;
    uint16_t tag;
    uint32_t seq;                 /* SL_LOG_ID_NONE — не прийнято: місця немає або тип невірний */
} LogIdEvt;

typedef enum
{
    JOURNAL_DUMP = 0,      /* d */
    JOURNAL_BENCH,         /* e: 100 тестових записів і читання назад */
    JOURNAL_CORRUPT,       /* z: зіпсувати останній запис */
    JOURNAL_ERASE          /* LOG ERASE */
} journal_cmd_t;

typedef struct
{
    QEvt    super;
    uint8_t cmd;           /* journal_cmd_t */
} LogCmdEvt;

/* ---- Camera (K05) ------------------------------------------------------------------ */

/* CAPTURE_REQ і CANCEL: кадр для запису тривоги alarm_id (номер у журналі) */
typedef struct
{
    QEvt     super;
    uint32_t alarm_id;
} CaptureReqEvt;

/* Результат кадру: рівно один на прийнятий CAPTURE_REQ, якщо його не скасовано (CANCEL) */
typedef struct
{
    QEvt     super;
    uint32_t event_id;   /* ID запису тривоги в журналі */
    uint32_t frame_id;   /* ID кадру у FrameStore; лише для SL_CAM_OK */
    uint8_t  status;     /* sl_cam_status_t */
} CaptureDoneEvt;

/* ---- Console --------------------------------------------------------------------- */

#define AO_LOG_TEXT   160U   /* найдовший рядок логу з "\r\n" і нулем */
#define AO_LINE_TEXT  48U    /* = CMD_LINE_MAX, найдовша команда з нулем */

typedef struct
{
    QEvt     super;
    uint16_t len;
    char     text[AO_LOG_TEXT];
} LogLineEvt;

typedef enum
{
    LINE_CMD = 0,          /* рядкова команда з великої літери, без "\r\n" */
    LINE_KEY,              /* однолітерна стендова команда */
    LINE_TOO_LONG,         /* рядок не вмістився в AO_LINE_TEXT */
    LINE_RX_LOST           /* прийом загубив байти, рядок відкинуто */
} line_kind_t;

typedef struct
{
    QEvt    super;
    uint8_t kind;          /* line_kind_t */
    char    text[AO_LINE_TEXT];
} LineEvt;

#endif /* AO_EVENTS_H */
