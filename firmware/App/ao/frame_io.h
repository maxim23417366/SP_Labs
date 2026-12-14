/**
  ******************************************************************************
  * @file    frame_io.h
  * @brief   ЛР5: запис і читання кадру у W25Q64 по одному обміну за RTC-крок.
  *
  *          Заміна блокувальних frame_store_write() / frame_store_read() для AO, у
  *          якого лежить буфер кадру (Camera): збереження після зйомки і CAM LOAD.
  *          Формат слота той самий (frame_store.h). Автомат лише вирішує, який обмін
  *          наступний; запит до AO Flash і опитування BUSY — у flash_client.h:
  *
  *            FrameIo_load(&io, id, buf, size);
  *            if (FrameIo_next(&io, &client, DEV_OK, &st)) → стан очікування
  *            FLASH_RES_DONE: if (FrameIo_next(&io, &client, st, &st)) → чекати далі
  *                            інакше кадр готовий, st — результат.
  *
  *          Кадр 38 400 Б: запис — 10 стирань + 150 сторінок + заголовок; між обмінами
  *          Flash вільна, тож журнал чекає не більше одного стирання.
  ******************************************************************************
  */
#ifndef FRAME_IO_H
#define FRAME_IO_H

#include <stddef.h>

#include "flash_client.h"
#include "frame_store.h"

typedef struct
{
    uint8_t        step;
    uint32_t       off;                       /* скільки даних уже оброблено */
    uint16_t       chunk;                     /* розмір поточного обміну */
    uint32_t       crc;
    uint8_t       *buf;
    size_t         size;
    frame_header_t hdr;
    uint8_t        raw[FRAME_HEADER_SIZE];
    uint8_t        back[FRAME_HEADER_SIZE];
} frame_io_t;

/* hdr: format, width, height, event_seq, data_len; frame_id — наступний номер кадру
 * (frame_store_t.next_id), який викликач збільшує після успіху. data не змінюється. */
void FrameIo_save(frame_io_t *io, const frame_header_t *hdr, uint32_t frame_id, uint8_t *data);

/* Після успіху io->hdr — заголовок, buf — дані з перевіреною CRC.
 * Помилки — як у frame_store_read(): ID — кадру немає, PARAM — малий буфер, STATE — CRC. */
void FrameIo_load(frame_io_t *io, uint32_t frame_id, uint8_t *buf, size_t size);

/* prev — результат попереднього обміну (для першого виклику DEV_OK). true — надіслано
 * наступний запит; false — кінець, *result — підсумок. */
bool FrameIo_next(frame_io_t *io, flash_client_t *c, dev_status_t prev, dev_status_t *result);

#endif /* FRAME_IO_H */
