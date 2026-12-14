/**
  * @file    busy_flash.h
  * @brief   W25Q64 з бітом BUSY: fake_w25q64 + час програмування і стирання.
  *
  *          Після 02h / 20h мікросхема зайнята program_ms / erase_ms (за
  *          Platform_Millis()); будь-яка команда, крім 05h, у цей час — помилка
  *          протоколу (справжня мікросхема її мовчки проігнорувала б).
  */
#ifndef BUSY_FLASH_H
#define BUSY_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "dev_bus.h"

extern uint32_t busy_flash_program_ms;
extern uint32_t busy_flash_erase_ms;
extern bool     busy_flash_absent;       /* MISO «висить»: читаються 0xFF */
extern unsigned busy_flash_violations;

void                 busy_flash_reset(void);
const dev_spi_bus_t *busy_flash_bus(void);

#endif /* BUSY_FLASH_H */
