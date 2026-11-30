/**
  ******************************************************************************
  * @file    platform_os.h
  * @brief   ЛР4 (H02): внутрішнє для Platform/ — м'ютекси шин і стан ядра.
  *
  *          docs/rtos-design.md §3.2. До старту планувальника (ініціалізація,
  *          self-test) і коли планувальник призупинено, працює лише один
  *          потік виконання, тож блокування пропускається, а Lock() одразу
  *          повертає true. Шинами не користуються з ISR.
  ******************************************************************************
  */
#ifndef PLATFORM_OS_H
#define PLATFORM_OS_H

#include <stdbool.h>
#include <stdint.h>

/* Тайм-аути м'ютексів (rtos-design.md §3.2; уточнює M02 після S3) */
#define TBD_I2C_MUTEX_MS   30U
#define TBD_SPI_MUTEX_MS   100U
/* mUartTx: рядок ≈ 5 мс, STATS ≈ 0,12 с; довше — це завислий незакінчений рядок */
#define TBD_UART_TX_LINE_MS 500U

typedef enum
{
  PLATFORM_LOCK_I2C = 0,   /* mI2c: I2C1 — MPU-6050, BMP180, LSM303D, SCCB OV7670 */
  PLATFORM_LOCK_SPI,       /* mSpi: SPI2 — W25Q64 (журнал і кадри) */
  PLATFORM_LOCK_UART_TX,   /* mUartTx: USART2 TX — один рядок логу (H03) */
  PLATFORM_LOCK_COUNT
} platform_lock_t;

/* 1 — планувальник працює (задачі, можна блокуватись), 0 — до старту або призупинено */
int  platform_os_running(void);

/* true — шина наша (або блокування не потрібне), false — тайм-аут. */
bool platform_os_lock(platform_lock_t which, uint32_t timeout_ms);
/* Віддає м'ютекс, лише якщо його тримає поточна задача (інакше — нічого). */
void platform_os_unlock(platform_lock_t which);

/* Мілісекунди → тіки ядра з округленням угору (1–9 мс при 100 Гц — 1 тік, не 0) */
uint32_t platform_os_ticks(uint32_t ms);

/* true — м'ютекс тримає поточна задача (рядок ще не закінчено) */
bool platform_os_held(platform_lock_t which);

/* Скільки разів Lock() не дочекався м'ютекса */
uint32_t platform_os_lock_timeouts(platform_lock_t which);

#endif /* PLATFORM_OS_H */
