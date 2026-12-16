/**
  ******************************************************************************
  * @file    ao_i2cbus.h
  * @brief   ЛР5: AO I2cBus — єдиний, хто працює з I2C1 (замість м'ютекса mI2c ЛР4).
  *
  *          Клієнти: Security (MPU-6050), Env (BMP180), Camera (SCCB OV7670).
  *          Пріоритет вищий за всіх клієнтів: запит виконується одразу, і задача
  *          середнього пріоритету не може його затримати.
  *
  *            serving  виконує BUS_REQ по одному, одразу відповідає BUS_DONE;
  *            fault    після TBD_BUS_FAILS_MAX збоїв шини поспіль: кожен BUS_REQ
  *                     одразу отримує DEV_ERR_BUS, а шина відновлюється за
  *                     часовою подією. Вийшло — назад у serving.
  *
  *          Збій — це помилка шини або тайм-аут. NACK і неправильний запит збоєм не
  *          вважаються: шина при цьому справна (немає пристрою), вирішує клієнт.
  *
  *          Обмін — опитування HAL на 100 кГц: 1 байт ≈ 90 мкс, читання 14 байтів
  *          MPU-6050 ≈ 1,6 мс (виміряно в ЛР4). Це довше за рекомендований RTC-крок
  *          1 мс — відхилення для звіту. Перетворення BMP180 тут не чекаємо: клієнт
  *          чекає його у своєму стані.
  ******************************************************************************
  */
#ifndef AO_I2CBUS_H
#define AO_I2CBUS_H

#include "ao_events.h"

#define TBD_BUS_FAILS_MAX     3U    /* збоїв поспіль до fault (методичка §5.8) */
#ifndef TBD_BUS_RECOVER_MS
#define TBD_BUS_RECOVER_MS    10U   /* період спроб відновлення (qp-design.md §4.1); тимчасове */
#endif

/* Доступ до шини без м'ютекса і без прихованого відновлення (Platform/platform_bus.c) */
typedef struct
{
    dev_status_t (*write)(uint8_t addr7, const uint8_t *data, size_t len);
    dev_status_t (*read_reg)(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len);
    dev_status_t (*sccb_read)(uint8_t addr7, uint8_t reg, uint8_t *val);
    dev_status_t (*probe)(uint8_t addr7);
    dev_status_t (*recover)(void);
} i2cbus_port_t;

typedef struct
{
    uint32_t requests;
    uint32_t errors;      /* збоїв шини (без NACK) */
    uint32_t nacks;
    uint32_t rejected;    /* відповідей з помилкою у fault */
    uint32_t faults;      /* входів у fault */
} i2cbus_stats_t;

void I2cBus_ctor(const i2cbus_port_t *port);

/* Запит до шини. У клієнта: AoMeter_start() → I2cBus_post…() → BUS_DONE → AoMeter_stop() */
void I2cBus_postWrite(QActive *from, uint16_t tag, uint8_t addr7, const uint8_t *data, uint8_t len);
void I2cBus_postRead(QActive *from, uint16_t tag, uint8_t addr7, uint8_t reg, uint8_t len);
void I2cBus_postSccbRead(QActive *from, uint16_t tag, uint8_t addr7, uint8_t reg);
void I2cBus_postProbe(QActive *from, uint16_t tag, uint8_t addr7);

/* Лише для діагностики (QSTAT, тести) */
void I2cBus_stats(i2cbus_stats_t *out);

/* Сценарій 9.3.1 A/B (H06, збірки QP-31-mutex*): шина без AO-власника — обмін у задачі клієнта під
 * м'ютексом mI2c. Сильні — Core/Src/qp_scenario.c (platform_os_lock), слабкі — true / нічого.
 * QpScn_I2cLock: false — тайм-аут м'ютекса (BUS_DONE з DEV_ERR_TIMEOUT). Вкладений вхід тією самою
 * задачею дозволено (Env тримає шину на все перетворення BMP180 і сам у ній читає) */
bool QpScn_I2cLock(void);
void QpScn_I2cUnlock(void);

/* Рядок «DIAG name=i2cbus …» у STATS (sl_diag.c). Слабка — порожня */
void I2cBus_PrintDiag(void);

#endif /* AO_I2CBUS_H */
