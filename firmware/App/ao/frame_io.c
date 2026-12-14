/**
  ******************************************************************************
  * @file    frame_io.c
  * @brief   ЛР5: кадр у W25Q64 по кроках (див. frame_io.h).
  ******************************************************************************
  */
#include "frame_io.h"

#include <string.h>

#include "crc32.h"

enum
{
    IO_IDLE = 0,
    SAVE_ERASE,        /* off — адреса сектора від початку слота */
    SAVE_DATA,
    SAVE_HEADER,
    SAVE_READ_BACK,
    SAVE_CHECK,
    LOAD_HEADER,
    LOAD_CHECK,
    LOAD_NEXT
};

void FrameIo_save(frame_io_t *io, const frame_header_t *hdr, uint32_t frame_id, uint8_t *data)
{
    memset(io, 0, sizeof(*io));
    io->hdr = *hdr;
    io->hdr.frame_id = frame_id;
    io->hdr.slot = (uint16_t)((frame_store_slot_addr(frame_id) - FLASH_FRAME_BASE) / FLASH_FRAME_SLOT_SIZE);
    io->buf = data;
    io->step = SAVE_ERASE;
}

void FrameIo_load(frame_io_t *io, uint32_t frame_id, uint8_t *buf, size_t size)
{
    memset(io, 0, sizeof(*io));
    io->hdr.frame_id = frame_id;
    io->buf = buf;
    io->size = size;
    io->step = LOAD_HEADER;
}

static bool finish(frame_io_t *io, dev_status_t st, dev_status_t *result)
{
    io->step = IO_IDLE;
    *result = st;
    return false;
}

static uint16_t next_chunk(frame_io_t const *io)
{
    uint32_t left = io->hdr.data_len - io->off;

    return (uint16_t)((left > W25Q64_PAGE_SIZE) ? W25Q64_PAGE_SIZE : left);
}

bool FrameIo_next(frame_io_t *io, flash_client_t *c, dev_status_t prev, dev_status_t *result)
{
    uint32_t base = frame_store_slot_addr(io->hdr.frame_id);

    if (prev != DEV_OK)
    {
        return finish(io, prev, result);
    }

    switch (io->step)
    {
        case SAVE_ERASE:
            if ((io->buf == NULL) || (io->hdr.frame_id == 0U) || (io->hdr.data_len == 0U) ||
                (io->hdr.data_len > FLASH_FRAME_MAX_DATA))
            {
                return finish(io, DEV_ERR_PARAM, result);
            }
            /* Сектор 0 із заголовком — першим: старий кадр зникає до зміни його даних */
            if (io->off < FLASH_FRAME_DATA_OFFSET + io->hdr.data_len)
            {
                FlashClient_request(c, FLASH_OP_ERASE, base + io->off, NULL, 0U);
                io->off += W25Q64_SECTOR_SIZE;
                return true;
            }
            io->off = 0U;
            io->crc = CRC32_INIT;
            io->step = SAVE_DATA;
            /* fall through */

        case SAVE_DATA:
            if (io->off < io->hdr.data_len)
            {
                io->chunk = next_chunk(io);
                io->crc = crc32_update(io->crc, &io->buf[io->off], io->chunk);
                FlashClient_request(c, FLASH_OP_PROGRAM, base + FLASH_FRAME_DATA_OFFSET + io->off,
                                    &io->buf[io->off], io->chunk);
                io->off += io->chunk;
                return true;
            }
            io->step = SAVE_HEADER;
            /* fall through */

        case SAVE_HEADER:
            /* Заголовок — останнім: лише тепер кадр вважається збереженим */
            io->hdr.data_crc = crc32_final(io->crc);
            frame_store_pack_header(&io->hdr, io->raw);
            FlashClient_request(c, FLASH_OP_PROGRAM, base, io->raw, sizeof(io->raw));
            io->step = SAVE_READ_BACK;
            return true;

        case SAVE_READ_BACK:
            FlashClient_request(c, FLASH_OP_READ, base, io->back, sizeof(io->back));
            io->step = SAVE_CHECK;
            return true;

        case SAVE_CHECK:
            return finish(io, (memcmp(io->raw, io->back, sizeof(io->raw)) == 0) ? DEV_OK : DEV_ERR_STATE,
                          result);

        case LOAD_HEADER:
            if ((io->buf == NULL) || (io->hdr.frame_id == 0U))
            {
                return finish(io, DEV_ERR_PARAM, result);
            }
            FlashClient_request(c, FLASH_OP_READ, base, io->raw, sizeof(io->raw));
            io->step = LOAD_CHECK;
            return true;

        case LOAD_CHECK:
        {
            uint32_t id = io->hdr.frame_id;

            if (!frame_store_unpack_header(io->raw, &io->hdr) || (io->hdr.frame_id != id))
            {
                return finish(io, DEV_ERR_ID, result);
            }
            if (io->size < io->hdr.data_len)
            {
                return finish(io, DEV_ERR_PARAM, result);
            }
            io->crc = CRC32_INIT;
            io->chunk = 0U;
            io->step = LOAD_NEXT;
        }
            /* fall through */

        case LOAD_NEXT:
            /* chunk байтів щойно прочитано */
            io->crc = crc32_update(io->crc, &io->buf[io->off], io->chunk);
            io->off += io->chunk;
            if (io->off >= io->hdr.data_len)
            {
                return finish(io, (crc32_final(io->crc) == io->hdr.data_crc) ? DEV_OK : DEV_ERR_STATE,
                              result);
            }
            io->chunk = next_chunk(io);
            FlashClient_request(c, FLASH_OP_READ, base + FLASH_FRAME_DATA_OFFSET + io->off,
                                &io->buf[io->off], io->chunk);
            return true;

        default:
            return finish(io, DEV_ERR_STATE, result);
    }
}
