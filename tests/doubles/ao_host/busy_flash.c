/**
  * @file    busy_flash.c
  */
#include "busy_flash.h"

#include <string.h>

#include "fake_w25q64.h"
#include "platform.h"
#include "w25q64.h"

uint32_t busy_flash_program_ms;
uint32_t busy_flash_erase_ms;
bool     busy_flash_absent;
unsigned busy_flash_violations;

static uint32_t s_ready_ms;
static uint8_t  s_cmd;
static bool     s_first;

static bool busy(void)
{
    return (int32_t)(s_ready_ms - Platform_Millis()) > 0;
}

static void b_select(void *ctx)
{
    s_first = true;
    s_cmd = 0U;
    fake_w25q64_bus()->select(ctx);
}

static void b_deselect(void *ctx)
{
    fake_w25q64_bus()->deselect(ctx);
    if (s_cmd == W25Q64_CMD_PAGE_PROGRAM)
    {
        s_ready_ms = Platform_Millis() + busy_flash_program_ms;
    }
    else if (s_cmd == W25Q64_CMD_SECTOR_ERASE)
    {
        s_ready_ms = Platform_Millis() + busy_flash_erase_ms;
    }
}

static dev_status_t b_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    dev_status_t st = fake_w25q64_bus()->transfer(ctx, tx, rx, len);

    if (s_first && (tx != NULL) && (len > 0U))
    {
        s_first = false;
        s_cmd = tx[0];
        if (busy() && (s_cmd != W25Q64_CMD_READ_STATUS1))
        {
            busy_flash_violations++;
        }
    }
    else if ((rx != NULL) && (st == DEV_OK))
    {
        if (busy_flash_absent)
        {
            memset(rx, 0xFF, len);
        }
        else if ((s_cmd == W25Q64_CMD_READ_STATUS1) && busy())
        {
            rx[0] |= W25Q64_SR1_BUSY;
        }
    }
    return st;
}

void busy_flash_reset(void)
{
    fake_w25q64_reset();
    busy_flash_program_ms = 1U;
    busy_flash_erase_ms = 64U;
    busy_flash_absent = false;
    busy_flash_violations = 0U;
    s_ready_ms = 0U;
}

const dev_spi_bus_t *busy_flash_bus(void)
{
    static dev_spi_bus_t bus;

    bus = *fake_w25q64_bus();
    bus.select = b_select;
    bus.deselect = b_deselect;
    bus.transfer = b_transfer;
    return &bus;
}
