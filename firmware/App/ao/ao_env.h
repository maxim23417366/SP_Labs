/**
  ******************************************************************************
  * @file    ao_env.h
  * @brief   ЛР5: AO Env — DHT11 і BMP180 (замість задачі env ЛР4), FR-14 і FR-15.
  *
  *          Кожне очікування датчика — стан і часова подія, а не затримка:
  *
  *            active      суперстан: період 2 с (ENV_TICK);
  *              idle        чекає періоду;
  *              dht         старт DHT11 (лінія LOW 20 мс), потім обмін;
  *              bmp_temp    BMP180: команда → 5 мс → читання UT;
  *              bmp_press   BMP180: команда → час за oss → читання UP, рядок ENV;
  *              fault       BMP180 не відповів TBD_ENV_FAILS_MAX циклів поспіль: DHT11
  *                          вимірюється далі, а BMP180 шукаємо кожні TBD_ENV_PROBE_MS.
  *
  *          BMP180 — лише через AO I2cBus; DHT11 має власний пін, тож належить Env.
  *
  *          ENV_WARNING (FR-14) іде одразу записом журналу в Storage, без Lock: засувкою
  *          ця подія не керує (qp-design.md §5.2).
  *
  *          Зйомка кадру: CAPTURE_WIN_OPEN / CLOSE. У вікні новий цикл не починається, а
  *          обмін з DHT11, старт якого вже почався, чекає кінця вікна: він ≈ 5 мс тримає
  *          планувальник і зіпсував би лінії кадру (§6.1).
  *
  *          Відхилення для звіту:
  *            - RTC-крок обміну з DHT11 ≈ 5 мс (> 1 мс): протокол датчика не можна
  *              перервати посередині; старт 20 мс винесено в часову подію;
  *            - відновлення до 100 мс — лише для BMP180. DHT11 можна читати не частіше
  *              1 разу на секунду (datasheet), тож він повертається з наступним періодом.
  ******************************************************************************
  */
#ifndef AO_ENV_H
#define AO_ENV_H

#include "ao_events.h"
#include "bmp180.h"

#define TBD_ENV_FAILS_MAX      3U      /* циклів поспіль без BMP180 до fault (§9.3, сценарій 7) */
#ifndef TBD_ENV_PROBE_MS
#define TBD_ENV_PROBE_MS       40U     /* з циклом DHT11 (≈ 25 мс) відновлення вкладається у 100 мс */
#endif
#define ENV_DHT_START_MS       20U     /* LOW ≥ 18 мс (datasheet DHT11), як у ЛР4 */
#define ENV_DHT_WINDOW_MAX_MS  1500U   /* найдовше чекання вікна зйомки (≈ 1–1,2 с); далі dht=err */

/* Platform_Dht11Start / Platform_Dht11Read */
typedef struct
{
    void         (*dht_start)(void);
    dev_status_t (*dht_read)(uint16_t high_us[40]);
} env_port_t;

typedef struct
{
    uint32_t cycles;
    uint32_t missed;           /* період настав, а попередній цикл ще триває */
    uint32_t faults;
    uint32_t deferred;         /* циклів, що чекали кінця зйомки */
    uint32_t bus_wait_max_us;  /* найдовше BUS_REQ → BUS_DONE: порівняння з mI2c ЛР4 */
    uint32_t bus_wait_avg_us;
} env_stats_t;

/* baro — результат bmp180_init() до старту ядра; NULL — датчика не було, почати з fault */
void Env_ctor(const env_port_t *port, const bmp180_t *baro);

/* Відмова DHT11 стану не змінює (BMP180 вимірюється далі), але після TBD_ENV_FAILS_MAX поспіль
 * друкується ENVAO,state=fault,sensor=dht11, а з першим вдалим читанням — state=ok. */

/* Лише для діагностики (QSTAT, тести) */
void Env_stats(env_stats_t *out);

#endif /* AO_ENV_H */
