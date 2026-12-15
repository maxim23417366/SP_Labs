/**
  ******************************************************************************
  * @file    ao_flash.h
  * @brief   ЛР5: AO Flash — єдиний, хто працює з W25Q64 на SPI2 (замість mSpi ЛР4).
  *
  *          Клієнти: Storage (журнал) і Camera (кадри). Пріоритет вищий за обох.
  *          Один запит — один короткий обмін: читання до 256 Б, запис сторінки або
  *          старт стирання (сторінка ≈ 0,7 мс при SCK 3 МГц).
  *
  *          Flash НЕ чекає, поки мікросхема програмує чи стирає. Якщо вона ще
  *          зайнята, відповідь — FLASH_DONE з busy = true, запит не виконано, і
  *          клієнт повторює його зі свого стану опитування (flash_client.h). Тож
  *          стирання 64 мс одного клієнта не тримає ні Flash, ні іншого клієнта.
  *
  *          Вікно зйомки: поки камера читає лінії, Flash не чіпає SPI — запит будь-якого
  *          клієнта відкладається і виконується після CAPTURE_WIN_CLOSE (прапорець
  *          App_CaptureActive() перевіряється під призупиненим планувальником).
  *
  *            serving  виконує запити;
  *            fault    після TBD_FLASH_FAILS_MAX збоїв поспіль: відповідає помилкою
  *                     одразу, за часовою подією перевіряє JEDEC ID і повертається.
  ******************************************************************************
  */
#ifndef AO_FLASH_H
#define AO_FLASH_H

#include "ao_events.h"
#include "w25q64.h"

#define TBD_FLASH_FAILS_MAX    3U
/* Відкладені у вікні зйомки: кожен клієнт тримає не більше одного запиту — Storage, міст задач
 * ЛР4 (один під mSpi), Camera (K05); +1 запас */
#define TBD_FLASH_HELD_LEN     4U     /* як у I2cBus (методичка §5.8) */
#ifndef TBD_FLASH_RECOVER_MS
#define TBD_FLASH_RECOVER_MS   100U   /* період перевірки JEDEC ID; тимчасове */
#endif

typedef struct
{
    uint32_t requests;
    uint32_t busy;        /* відповідей «ще зайнята» */
    uint32_t errors;
    uint32_t rejected;    /* відповідей з помилкою у fault */
    uint32_t faults;
    uint32_t capture_held; /* запитів, відкладених до кінця вікна зйомки (будь-якого клієнта) */
} flash_stats_t;

/* dev — після w25q64_init() (перевірка JEDEC ID до старту ядра) */
void Flash_ctor(w25q64_t *dev);

/* Лише для діагностики (QSTAT, тести) */
void Flash_stats(flash_stats_t *out);

/* Рядок «DIAG name=flash …» у STATS (sl_diag.c). Слабка — порожня */
void Flash_PrintDiag(void);

#endif /* AO_FLASH_H */
