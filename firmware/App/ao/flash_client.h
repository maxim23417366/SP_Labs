/**
  ******************************************************************************
  * @file    flash_client.h
  * @brief   ЛР5: запит клієнта до AO Flash — пам'ять запиту, повтор, тайм-аут, вимір.
  *
  *          Поле структури AO-клієнта (Storage, Camera). Клієнт має два стани:
  *            очікування відповіді  FLASH_DONE → FlashClient_done():
  *                                    FLASH_RES_BUSY  → стан опитування;
  *                                    FLASH_RES_DONE  → наступний крок роботи;
  *            опитування            часова подія FLASH_POLL через TBD_FLASH_POLL_MS →
  *                                  FlashClient_retry() → назад в очікування.
  *          Це заміна «while (busy) vTaskDelay(1)» з w25q64.c.
  *
  *          Вікно зйомки (FlashClient_hold): поки камера читає лінії кадру, запит і повторне
  *          опитування не надсилаються, а чекають кінця вікна. Обмін SPI на час кадру CS↓…CS↑
  *          зупиняє перемикання задач (platform_bus.c), і камера пропускала лінії (short_frame),
  *          як у ЛР4 без відкладання задачі storage (capture_gate.h). Стирання чи запис, початі до
  *          вікна, мікросхема закінчує сама; після вікна перше ж опитування бачить «готово».
  ******************************************************************************
  */
#ifndef FLASH_CLIENT_H
#define FLASH_CLIENT_H

#include "ao_events.h"
#include "ao_meter.h"
#include "w25q64.h"

#ifndef TBD_FLASH_POLL_MS
#define TBD_FLASH_POLL_MS   1U   /* як vTaskDelay(1) у ЛР4 */
#endif

/* Скільки чекати готовності: своє стирання (tSE ≤ 400 мс) + стирання, яке встиг
 * почати інший клієнт + запис сторінки (tPP ≤ 3 мс). Далі — DEV_ERR_TIMEOUT. */
#define FLASH_BUSY_LIMIT_MS (2U * W25Q64_ERASE_TIMEOUT_MS + W25Q64_PROGRAM_TIMEOUT_MS)

typedef struct
{
    QActive   *ao;
    uint8_t   *buf;
    uint32_t   addr;
    uint16_t   len;
    uint16_t   tag;        /* номер запиту: відповідь на старий запит відкидається */
    uint8_t    op;
    uint32_t   t0_ms;      /* перша спроба */
    ao_meter_t wait;       /* FLASH_REQ → FLASH_DONE, без опитування BUSY */
    uint32_t   held;       /* запитів і опитувань, відкладених до кінця вікна */
    bool       hold;       /* вікно зйомки відкрите */
    bool       pending;    /* запит чекає кінця вікна */
} flash_client_t;

typedef enum
{
    FLASH_RES_STALE = 0,   /* не на цей запит — ігнорувати */
    FLASH_RES_BUSY,
    FLASH_RES_DONE         /* *st — результат */
} flash_res_t;

void        FlashClient_init(flash_client_t *c, QActive *ao);
void        FlashClient_request(flash_client_t *c, flash_op_t op, uint32_t addr, uint8_t *buf,
                                uint16_t len);
void        FlashClient_retry(flash_client_t *c);
flash_res_t FlashClient_done(flash_client_t *c, FlashDoneEvt const *e, dev_status_t *st);

/* Вікно зйомки: true — не надсилати нічого до кінця вікна; false — надіслати те, що чекало */
void        FlashClient_hold(flash_client_t *c, bool on);

#endif /* FLASH_CLIENT_H */
