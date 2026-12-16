
/**
  ******************************************************************************
  * @file    app.c
  * @brief   Ініціалізація пристроїв SmartLock в одній прошивці.
  *
  *          ЛР3 (I02): App_Loop() — один прохід Super Loop (sched.c) по задачах з
  *          app_tasks.c. Стенд ЛР2 (self-test, однолітерні команди) збережено.
  *          ЛР3: App_SensorService() — повторна ініціалізація MPU-6050 не лише
  *          під час старту, а й після несправності (опис — app.h).
  ******************************************************************************
  */

#include "app.h"

#include "app_config.h"
#include "app_os.h"
#include "app_tasks.h"
#include "cam_test.h"
#include "frames.h"
#include "platform.h"
#include "sched.h"
#include "self_test.h"
#include "sl_security.h"   /* TBD_MPU_RETRY_MS — той самий період, що й у задачі security */
#include "stand_test.h"
#include "storage.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

App_Devices app_devices;

/* Виведення повідомлень self-test через UART */
static void self_test_uart_output(const char *line, void *context)
{
    (void)context;

    if (line != NULL)
    {
        printf("%s\n", line);
    }
}

/* ЛР4 (H04): поріг і тривалість апаратного детектора руху MPU-6050. Стартові
 * значення: поріг нижчий за TBD_TAMPER_THRESHOLD_MG (200 mg суми трьох осей), бо
 * детектор порівнює кожну вісь окремо; уточнює I06 (10 ударів під час зйомки). */
#ifndef TBD_MPU_MOT_THR_MG
#define TBD_MPU_MOT_THR_MG   100U
#endif
#ifndef TBD_MPU_MOT_DUR_MS
#define TBD_MPU_MOT_DUR_MS   1U
#endif

/* Ініціалізація пристроїв SmartLock */
static void devices_init(void)
{
    App_Devices *d = &app_devices;

    d->mpu_status = mpu6050_init(
        &d->mpu,
        Platform_SensorI2c(),
        MPU6050_I2C_ADDR
    );
    /* ЛР4 (H04, issue #57): удар піднімає MPU_INT (PB5) і тримає до наступного
     * читання — ISR EXTI9_5 фіксує момент (mpu_lat), удар не губиться під час зйомки */
    if (d->mpu_status == DEV_OK)
    {
        d->mpu_status = mpu6050_enable_motion_int(&d->mpu, TBD_MPU_MOT_THR_MG, TBD_MPU_MOT_DUR_MS);
    }

    d->baro_status = bmp180_init(
        &d->baro,
        Platform_SensorI2c(),
        Platform_DelayMs,
        0U
    );

    d->flash_status = w25q64_init(
        &d->flash,
        Platform_FlashSpi(),
        Platform_DelayMs
    );

    d->accel_status = lsm303d_init(
        &d->accel,
        Platform_SensorI2c(),
        LSM303D_I2C_ADDR
    );
}

/* Формування структурованого звіту самоперевірки:
 * перевірки всіх пристроїв стенда (stand_test.c) і звіт (self_test.c) */
static void devices_self_test(void)
{
    SelfTest_SetOutput(self_test_uart_output, NULL);

    (void)StandTest_Run();
}

/* Перший рядок UART-логу: яка саме збірка працює (методичка §5.2);
 * I10: те саме — команда VER, якщо термінал відкрито вже після старту.
 * GIT_HASH вклеєно в рядок формату (а не через %s): у firmware.elf лежить цілий
 * «BUILD,fw=SmartLock,lab=LR3,git=<хеш>,», його й шукає scripts/check_firmware.sh */
void App_PrintBuild(void)
{
    printf("BUILD,fw=SmartLock,lab=LR3,git=" GIT_HASH ",cpu_hz=%lu,loop=%s\r\n",
           (unsigned long)Platform_CpuHz(), App_LoopName());
}

/* Запуск прикладної логіки */
void App_Init(void)
{
    App_PrintBuild();
    Platform_BringUp();
    devices_init();
    devices_self_test();
    Storage_BenchHelp();   /* клавіші журналу (d, e, z) — їх виконує AO Storage; клавіш стенда ЛР2 у ЛР5 немає */
    Storage_Init();    /* журнал W25Q64: монтування, BOOT, нумерація подій після рестарту */
    Frames_Init();     /* слоти кадрів W25Q64 */
    /* ЛР5 (K05): OV7670 налаштовує AO Camera одразу після старту — по SCCB через I2cBus, а не тут */
    AppTasks_Init();   /* час, черга подій, таблиця задач (без виводу) */
    AppTasks_PrintMem();   /* I06: пам'ять після self-test (найглибші виклики старту) */
}
