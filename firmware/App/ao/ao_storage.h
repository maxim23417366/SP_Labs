/**
  ******************************************************************************
  * @file    ao_storage.h
  * @brief   ЛР5: AO Storage — журнал подій у W25Q64 (замість задачі storage і mLog ЛР4).
  *
  *          Монтування журналу і запис BOOT — до старту ядра, блокувальною
  *          Storage_Init() з ЛР3–ЛР4 (storage.c). Далі журнал змінює лише цей AO, а
  *          кожен обмін з Flash — окремий RTC-крок через AO Flash:
  *
  *            idle       вільний; бере записи з черги прийнятих по одному;
  *            off        журнал вимкнено (немає Flash або 3 невдалі стирання поспіль):
  *                       записи лише друкуються з flash=err;
  *            busy       суперстан роботи: команди відкладаються;
  *              exchange   запит відправлено, чекаємо FLASH_DONE;
  *              polling    мікросхема зайнята (запис, стирання): часова подія замість
  *                         vTaskDelay(1);
  *              reporting  Console не взяла рядок (UART повільніший) — повтор, рядок
  *                         не губиться (FR-12).
  *
  *          Прийняття (qp-design.md §4.4): LOG у будь-якому стані за один крок отримує номер
  *          (seq) і відповідь LOG_ID, а сам запис іде в чергу відкладених (QActive_defer),
  *          навіть в idle. Порядок у ній = порядок номерів, тож у Flash вони лише ростуть.
  *          Немає місця — номер не видається: LOG_ID{SL_LOG_ID_NONE} і dropped.
  *
  *          Формат рядків — як у ЛР3–ЛР4 (sl_journal.c, storage.c). Вивід журналу (d)
  *          поступається новим записам: між рядками Storage записує відкладене.
  ******************************************************************************
  */
#ifndef AO_STORAGE_H
#define AO_STORAGE_H

#include "ao_events.h"
#include "flash_log.h"

/* Відкладені записи: стільки ж, скільки FIFO журналу ЛР4, з тим самим резервом для PHOTO */
#define STORAGE_DEFER_LEN      TBD_JOURNAL_FIFO_LEN
#define STORAGE_DEFER_RESERVE  TBD_JOURNAL_FIFO_RESERVE

typedef struct
{
    uint32_t stored;
    uint32_t unsaved;      /* у Flash не записано (flash=err) */
    uint32_t dropped;      /* не прийнято: пул, черга або черга відкладених повна */
    uint32_t deferred;     /* скільки разів запис відкладено */
    uint32_t defer_peak;
    uint32_t pending;      /* прийнято, ще не записано */
    uint32_t last_id;      /* останній виданий номер */
    uint32_t errors;       /* помилок стирання і запису */
    uint32_t flash_wait_max_us;
    uint32_t capture_held; /* запитів до Flash, відкладених до кінця вікна зйомки */
} storage_stats_t;

/* log — змонтований журнал; ready = false — почати в стані off; next_id — номер першого запису
 * (не менший за log->next_seq). Монтує Storage_Init() зі storage.c до старту ядра. */
void Storage_AoCtor(flash_log_t *log, bool ready, uint32_t next_id);

/* Місця в черзі Storage, які завжди вільні для подій без запасу (інакше Q_onError): FLASH_DONE,
 * часова FLASH_POLL, власна LOG_CMD (продовжити вивід), QActive_recall() і публіковані
 * CAPTURE_WIN_OPEN / CLOSE */
#define STORAGE_QUEUE_RESERVE  6U
/* Блоки пулу, які записи журналу лишають запитам до Flash і I2cBus та їх відповідям */
#define STORAGE_POOL_MARGIN    6U

/* Запис журналу від будь-якого AO. true — LOG_ID прийде (якщо replyTo не NULL); false — немає місця
 * в пулі або черзі: LOG_ID не буде, росте dropped, як повна FIFO у ЛР4. */
bool Storage_post(QActive *replyTo, uint16_t tag, const sl_log_rec_t *rec);

/* Лише для діагностики (QSTAT, тести) */
void Storage_stats(storage_stats_t *out);

#endif /* AO_STORAGE_H */
