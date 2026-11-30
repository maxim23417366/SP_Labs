/**
  ******************************************************************************
  * @file    mpu6050.h
  * @brief   Драйвер акселерометра/гіроскопа MPU-6050, I2C.
  *
  *          Джерела: InvenSense MPU-6000/MPU-6050 Product Specification
  *          PS-MPU-6000A-00 rev 3.4 (розд. 6.1–6.2: чутливість), Register Map
  *          RM-MPU-6000A-00 rev 4.2 (регістри 0x1B, 0x1C, 0x3B–0x48, 0x6B, 0x75).
  ******************************************************************************
  */
#ifndef MPU6050_H
#define MPU6050_H

#include "dev_bus.h"

#define MPU6050_I2C_ADDR          0x68U   /* AD0 = 0; 0x69 при AD0 = 1 */
#define MPU6050_REG_GYRO_CONFIG   0x1BU
#define MPU6050_REG_ACCEL_CONFIG  0x1CU
#define MPU6050_REG_ACCEL_XOUT_H  0x3BU   /* 0x3B..0x48: accel XYZ, temp, gyro XYZ */
#define MPU6050_REG_PWR_MGMT_1    0x6BU
/* ЛР4 (H04, issue #57): апаратне виявлення руху з перериванням на INT (PB5).
 * MPU-6000/6050 Register Map rev 3.2: MOT_THR, MOT_DUR, ACCEL_HPF у ACCEL_CONFIG[2:0]. */
#define MPU6050_REG_MOT_THR       0x1FU   /* поріг, 1 LSB = 2 mg */
#define MPU6050_REG_MOT_DUR       0x20U   /* тривалість понад поріг, 1 LSB = 1 мс */
#define MPU6050_REG_INT_PIN_CFG   0x37U
#define MPU6050_REG_INT_ENABLE    0x38U
#define MPU6050_REG_INT_STATUS    0x3AU
#define MPU6050_INT_PIN_LATCH     0x20U   /* LATCH_INT_EN: INT тримається до зняття */
#define MPU6050_INT_PIN_RD_CLEAR  0x10U   /* INT_RD_CLEAR: знімає будь-яке читання */
#define MPU6050_INT_MOT           0x40U   /* MOT_EN / MOT_INT */
#define MPU6050_ACCEL_HPF_5HZ     0x01U   /* фільтр для детектора руху: прибирає 1 g тяжіння */
#define MPU6050_REG_WHO_AM_I      0x75U
#define MPU6050_WHO_AM_I_VALUE    0x68U   /* не залежить від AD0 */
#define MPU6050_PWR_CLK_PLL_XGYRO 0x01U   /* SLEEP = 0, тактування від PLL гіроскопа X */
#define MPU6050_PWR_SLEEP         0x40U   /* біт SLEEP; після подачі живлення PWR_MGMT_1 = 0x40 */
#define MPU6050_SAMPLE_LEN        14U

/* Діапазони, які налаштовує mpu6050_init(): ±2 g і ±250 °/s */
#define MPU6050_ACCEL_LSB_PER_G   16384
#define MPU6050_GYRO_LSB_PER_DPS  131

typedef struct
{
  int16_t ax, ay, az;
  int16_t temp;
  int16_t gx, gy, gz;
} mpu6050_raw_t;

typedef struct
{
  int32_t ax_mg, ay_mg, az_mg;        /* міліg */
  int32_t temp_cdeg;                  /* 0,01 °C */
  int32_t gx_mdps, gy_mdps, gz_mdps;  /* міліградуси за секунду */
} mpu6050_data_t;

typedef struct
{
  const dev_i2c_bus_t *bus;
  uint8_t              addr7;
  uint8_t              mot_thr;   /* ЛР4: MOT_THR, 0 — переривання руху вимкнене */
  uint8_t              mot_dur;   /* ЛР4: MOT_DUR, мс */
} mpu6050_t;

/* Перевіряє WHO_AM_I, будить датчик, задає діапазони ±2 g / ±250 °/s і
 * зчитуванням PWR_MGMT_1 переконується, що датчик справді вийшов зі сну
 * (інакше DEV_ERR_STATE). */
dev_status_t mpu6050_init(mpu6050_t *dev, const dev_i2c_bus_t *bus, uint8_t addr7);

/* Перевірка стану без повторної ініціалізації: одне читання PWR_MGMT_1 (~0,3 мс).
 *   DEV_OK        — датчик працює так, як його налаштував mpu6050_init();
 *   DEV_ERR_STATE — датчик перезапустився (втрата живлення, виймання модуля
 *                   під напругою): регістри повернулись до значень після
 *                   скидання, він спить і віддає нулі без помилки шини
 *                   (docs/lab_3/driver-audit.md, дефект 1);
 *   інше          — помилка шини, як у read_reg. */
dev_status_t mpu6050_check(mpu6050_t *dev);

/* Повторна ініціалізація з тими самими шиною й адресою, що в mpu6050_init()
 * (після DEV_ERR_STATE або серії помилок шини). Без затримок: якщо датчик
 * після подачі живлення ще не відповідає, повертається помилка, і App/
 * пробує пізніше. DEV_ERR_PARAM — mpu6050_init() ще не викликали. */
dev_status_t mpu6050_recover(mpu6050_t *dev);

/* ЛР4 (H04, issue #57): переривання «рух / удар» на виводі INT.
 * Датчик сам порівнює прискорення (після фільтра 5 Гц, без тяжіння) з порогом
 * thr_mg (крок 2 mg, 2..510) і, якщо поріг перевищено довше за dur_ms, піднімає INT
 * (активна 1, push-pull) і тримає його, доки не прочитають будь-який регістр
 * (security читає прискорення раз на 20 мс) — тож короткий удар не губиться, навіть
 * коли задача зайнята. Налаштування запам'ятовується: mpu6050_recover() його
 * відновлює. thr_mg = 0 — вимкнути. Викликати після mpu6050_init(). */
dev_status_t mpu6050_enable_motion_int(mpu6050_t *dev, uint16_t thr_mg, uint8_t dur_ms);

/* Прапорці INT_STATUS (MPU6050_INT_MOT — був рух). Читання знімає фіксацію INT. */
dev_status_t mpu6050_read_int_status(mpu6050_t *dev, uint8_t *status);

/* Одне багатобайтове читання 0x3B..0x48 (14 байт). DEV_ERR_PARAM — dev не
 * ініціалізовано. */
dev_status_t mpu6050_read_raw(mpu6050_t *dev, mpu6050_raw_t *raw);

/* Розбір 14 байт у порядку регістрів (старший байт першим). */
void mpu6050_parse(const uint8_t buf[MPU6050_SAMPLE_LEN], mpu6050_raw_t *raw);

/* Перетворення у фізичні одиниці для діапазонів ±2 g / ±250 °/s. */
void mpu6050_convert(const mpu6050_raw_t *raw, mpu6050_data_t *out);

/* Перевірка правдоподібності в спокої: |a| = 1 g ± tol_mg. */
int mpu6050_is_at_rest(const mpu6050_data_t *d, uint32_t tol_mg);

#endif /* MPU6050_H */
