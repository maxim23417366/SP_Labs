/**
  ******************************************************************************
  * @file    w25q64.c
  * @brief   Драйвер W25Q64: JEDEC ID, читання, запис сторінки, стирання сектора.
  *
  *          Кожна інструкція — окремий кадр із утриманим CS#: CS# опускається
  *          перед байтом команди і піднімається після останнього байта.
  *          Запис і стирання виконуються лише після Write Enable (06h), а
  *          підняття CS# після 02h/20h запускає внутрішній цикл (BUSY = 1).
  *
  *          ЛР4 (H02): кожна публічна операція тримає шину (bus->lock) від
  *          першого до останнього кадру. Інакше кадр іншої задачі між 06h і
  *          02h або під час BUSY зробив би запис мовчки проігнорованим.
  ******************************************************************************
  */
#include "w25q64.h"

/* Один кадр: заголовок (команда + адреса) і необов'язкова фаза даних.
 * CS# піднімається завжди, навіть якщо обмін завершився помилкою. */
static dev_status_t frame(w25q64_t *dev, const uint8_t *hdr, size_t hdr_len,
                          const uint8_t *tx, uint8_t *rx, size_t len)
{
  const dev_spi_bus_t *bus = dev->bus;
  dev_status_t st;

  bus->select(bus->ctx);
  st = bus->transfer(bus->ctx, hdr, NULL, hdr_len);
  if ((st == DEV_OK) && (len > 0U))
  {
    st = bus->transfer(bus->ctx, tx, rx, len);
  }
  bus->deselect(bus->ctx);
  return st;
}

static void put_addr(uint8_t *hdr, uint8_t cmd, uint32_t addr)
{
  hdr[0] = cmd;
  hdr[1] = (uint8_t)(addr >> 16);
  hdr[2] = (uint8_t)(addr >> 8);
  hdr[3] = (uint8_t)addr;
}

static dev_status_t bus_lock(const w25q64_t *dev)
{
  return (dev->bus->lock != NULL) ? dev->bus->lock(dev->bus->ctx) : DEV_OK;
}

static dev_status_t bus_unlock(const w25q64_t *dev, dev_status_t st)
{
  if (dev->bus->unlock != NULL)
  {
    dev->bus->unlock(dev->bus->ctx);
  }
  return st;
}

static dev_status_t read_jedec_id(w25q64_t *dev, uint8_t id[3])
{
  const uint8_t cmd = W25Q64_CMD_JEDEC_ID;

  return frame(dev, &cmd, 1U, NULL, id, 3U);
}

static dev_status_t read_status(w25q64_t *dev, uint8_t *sr1)
{
  const uint8_t cmd = W25Q64_CMD_READ_STATUS1;

  return frame(dev, &cmd, 1U, NULL, sr1, 1U);
}

/* Обмін через власника. Очікування готовності — тут, у задачі, що викликала драйвер: своє
 * стирання + стирання, яке встиг почати інший клієнт, + сторінка */
static dev_status_t remote(w25q64_t *dev, w25q64_op_t op, uint32_t addr, uint8_t *buf, size_t len)
{
  for (uint32_t elapsed = 0U; ; elapsed++)
  {
    bool busy = false;
    dev_status_t st = dev->exec(op, addr, buf, len, &busy);

    if ((st != DEV_OK) || !busy)
    {
      return st;
    }
    if (elapsed >= (2U * W25Q64_ERASE_TIMEOUT_MS) + W25Q64_PROGRAM_TIMEOUT_MS)
    {
      return DEV_ERR_TIMEOUT;
    }
    dev->delay_ms(1U);
  }
}

/* Запустити запис чи стирання і дочекатися кінця — як блокувальні функції нижче */
static dev_status_t remote_cycle(w25q64_t *dev, w25q64_op_t op, uint32_t addr, uint8_t *buf, size_t len)
{
  dev_status_t st = remote(dev, op, addr, buf, len);

  return (st != DEV_OK) ? st : remote(dev, W25Q64_OP_STATUS, 0U, NULL, 0U);
}

static dev_status_t remote_read(w25q64_t *dev, uint32_t addr, uint8_t *data, size_t len)
{
  dev_status_t st = DEV_OK;

  while ((st == DEV_OK) && (len > 0U))
  {
    size_t n = (len > W25Q64_PAGE_SIZE) ? W25Q64_PAGE_SIZE : len;

    st = remote(dev, W25Q64_OP_READ, addr, data, n);
    addr += (uint32_t)n;
    data += n;
    len -= n;
  }
  return st;
}

dev_status_t w25q64_read_jedec_id(w25q64_t *dev, uint8_t id[3])
{
  dev_status_t st;

  if (dev->exec != NULL)
  {
    return remote(dev, W25Q64_OP_JEDEC, 0U, id, 3U);
  }
  st = bus_lock(dev);

  return (st != DEV_OK) ? st : bus_unlock(dev, read_jedec_id(dev, id));
}

dev_status_t w25q64_read_status(w25q64_t *dev, uint8_t *sr1)
{
  dev_status_t st;

  if (dev->exec != NULL)
  {
    bool busy = false;

    st = dev->exec(W25Q64_OP_STATUS, 0U, NULL, 0U, &busy);
    *sr1 = busy ? W25Q64_SR1_BUSY : 0U;
    return st;
  }
  st = bus_lock(dev);

  return (st != DEV_OK) ? st : bus_unlock(dev, read_status(dev, sr1));
}

static dev_status_t wait_ready(w25q64_t *dev, uint32_t timeout_ms)
{
  uint8_t sr1 = 0U;

  for (uint32_t elapsed = 0U; ; elapsed++)
  {
    dev_status_t st = read_status(dev, &sr1);
    if (st != DEV_OK)
    {
      return st;
    }
    if ((sr1 & W25Q64_SR1_BUSY) == 0U)
    {
      return DEV_OK;
    }
    if (elapsed >= timeout_ms)
    {
      return DEV_ERR_TIMEOUT;
    }
    dev->delay_ms(1U);
  }
}

/* Write Enable і перевірка, що флешка справді встановила WEL: інакше
 * наступна 02h/20h буде мовчки проігнорована (наприклад, при /WP = 0). */
static dev_status_t write_enable(w25q64_t *dev)
{
  const uint8_t cmd = W25Q64_CMD_WRITE_ENABLE;
  uint8_t sr1 = 0U;
  dev_status_t st = frame(dev, &cmd, 1U, NULL, NULL, 0U);

  if (st == DEV_OK)
  {
    st = read_status(dev, &sr1);
  }
  if ((st == DEV_OK) && ((sr1 & W25Q64_SR1_WEL) == 0U))
  {
    st = DEV_ERR_STATE;
  }
  return st;
}

dev_status_t w25q64_init(w25q64_t *dev, const dev_spi_bus_t *bus, dev_delay_ms_fn delay_ms)
{
  dev_status_t st;

  if ((dev == NULL) || (bus == NULL) || (delay_ms == NULL))
  {
    return DEV_ERR_PARAM;
  }
  dev->bus      = bus;
  dev->delay_ms = delay_ms;
  dev->exec     = NULL;

  st = w25q64_read_jedec_id(dev, dev->jedec_id);
  if (st != DEV_OK)
  {
    return st;
  }
  /* Без мікросхеми MISO «висить» і читається FF FF FF або 00 00 00 */
  if ((dev->jedec_id[0] != W25Q64_JEDEC_MANUFACTURER) ||
      (dev->jedec_id[1] != W25Q64_JEDEC_MEMORY_TYPE) ||
      (dev->jedec_id[2] != W25Q64_JEDEC_CAPACITY))
  {
    return DEV_ERR_ID;
  }
  return DEV_OK;
}

dev_status_t w25q64_read(w25q64_t *dev, uint32_t addr, uint8_t *data, size_t len)
{
  uint8_t hdr[4];
  dev_status_t st;

  if ((data == NULL) || (len == 0U) || (addr >= W25Q64_SIZE_BYTES) ||
      (len > W25Q64_SIZE_BYTES - addr))
  {
    return DEV_ERR_PARAM;
  }
  if (dev->exec != NULL)
  {
    return remote_read(dev, addr, data, len);
  }
  put_addr(hdr, W25Q64_CMD_READ_DATA, addr);
  st = bus_lock(dev);
  return (st != DEV_OK) ? st : bus_unlock(dev, frame(dev, hdr, sizeof(hdr), NULL, data, len));
}

static dev_status_t start_page(w25q64_t *dev, uint32_t addr, const uint8_t *data, size_t len)
{
  uint8_t hdr[4];
  dev_status_t st = write_enable(dev);

  if (st != DEV_OK)
  {
    return st;
  }
  put_addr(hdr, W25Q64_CMD_PAGE_PROGRAM, addr);
  return frame(dev, hdr, sizeof(hdr), data, NULL, len);
}

static dev_status_t write_page(w25q64_t *dev, uint32_t addr, const uint8_t *data, size_t len)
{
  dev_status_t st = start_page(dev, addr, data, len);

  return (st != DEV_OK) ? st : wait_ready(dev, W25Q64_PROGRAM_TIMEOUT_MS);
}

/* Перехід через межу сторінки флешка «загортає» на її початок і псує дані */
static int page_args_ok(uint32_t addr, const uint8_t *data, size_t len)
{
  return (data != NULL) && (len != 0U) && (addr < W25Q64_SIZE_BYTES) &&
         ((addr % W25Q64_PAGE_SIZE) + len <= W25Q64_PAGE_SIZE);
}

dev_status_t w25q64_start_page(w25q64_t *dev, uint32_t addr, const uint8_t *data, size_t len)
{
  dev_status_t st;

  if (!page_args_ok(addr, data, len))
  {
    return DEV_ERR_PARAM;
  }
  st = bus_lock(dev);
  return (st != DEV_OK) ? st : bus_unlock(dev, start_page(dev, addr, data, len));
}

dev_status_t w25q64_write_page(w25q64_t *dev, uint32_t addr, const uint8_t *data, size_t len)
{
  dev_status_t st;

  if (!page_args_ok(addr, data, len))
  {
    return DEV_ERR_PARAM;
  }
  if (dev->exec != NULL)
  {
    return remote_cycle(dev, W25Q64_OP_PROGRAM, addr, (uint8_t *)data, len);   /* лише читається */
  }
  st = bus_lock(dev);
  return (st != DEV_OK) ? st : bus_unlock(dev, write_page(dev, addr, data, len));
}

static dev_status_t start_erase(w25q64_t *dev, uint32_t addr)
{
  uint8_t hdr[4];
  dev_status_t st = write_enable(dev);

  if (st != DEV_OK)
  {
    return st;
  }
  put_addr(hdr, W25Q64_CMD_SECTOR_ERASE, addr);
  return frame(dev, hdr, sizeof(hdr), NULL, NULL, 0U);
}

static dev_status_t erase_sector(w25q64_t *dev, uint32_t addr)
{
  dev_status_t st = start_erase(dev, addr);

  return (st != DEV_OK) ? st : wait_ready(dev, W25Q64_ERASE_TIMEOUT_MS);
}

dev_status_t w25q64_start_erase(w25q64_t *dev, uint32_t addr)
{
  dev_status_t st;

  if ((addr >= W25Q64_SIZE_BYTES) || ((addr % W25Q64_SECTOR_SIZE) != 0U))
  {
    return DEV_ERR_PARAM;
  }
  st = bus_lock(dev);
  return (st != DEV_OK) ? st : bus_unlock(dev, start_erase(dev, addr));
}

dev_status_t w25q64_erase_sector(w25q64_t *dev, uint32_t addr)
{
  dev_status_t st;

  if ((addr >= W25Q64_SIZE_BYTES) || ((addr % W25Q64_SECTOR_SIZE) != 0U))
  {
    return DEV_ERR_PARAM;
  }
  if (dev->exec != NULL)
  {
    return remote_cycle(dev, W25Q64_OP_ERASE, addr, NULL, 0U);
  }
  st = bus_lock(dev);
  return (st != DEV_OK) ? st : bus_unlock(dev, erase_sector(dev, addr));
}
