/**
  ******************************************************************************
  * @file    platform_os.c
  * @brief   ЛР4 (H02): затримки й м'ютекси шин поверх FreeRTOS.
  *
  *          Platform_DelayMs: у задачі — vTaskDelay (процесор віддається іншим
  *          задачам), до старту ядра — HAL_Delay (self-test у App_Init).
  *          Нею ж чекають драйвери: BMP180 (перетворення), W25Q64 (BUSY).
  *
  *          М'ютекси статичні й створюються під час першого блокування вже
  *          в задачі: створення об'єкта ядра до vTaskStartScheduler() лишає
  *          BASEPRI піднятим до старту планувальника, і переривання з
  *          пріоритетом ≥ 5 (EXTI) мовчали б увесь self-test.
  ******************************************************************************
  */
#include "board.h"
#include "platform.h"
#include "platform_os.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

static StaticSemaphore_t s_mutex_buf[PLATFORM_LOCK_COUNT];
static SemaphoreHandle_t s_mutex[PLATFORM_LOCK_COUNT];
static volatile uint32_t s_timeouts[PLATFORM_LOCK_COUNT];

static const char *const s_names[PLATFORM_LOCK_COUNT] = { "mI2c", "mSpi", "mUartTx" };

int platform_os_running(void)
{
  return xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

/* Мілісекунди → тіки з округленням угору: при 100 Гц (сценарій 6, H05) 1–9 мс
 * дають 1 тік, а не 0 (pdMS_TO_TICKS округлює вниз). */
static TickType_t ms_to_ticks(uint32_t ms)
{
  uint64_t t = (((uint64_t)ms * configTICK_RATE_HZ) + 999U) / 1000U;

  return (t > (uint64_t)portMAX_DELAY - 1U) ? (portMAX_DELAY - 1U) : (TickType_t)t;
}

uint32_t platform_os_ticks(uint32_t ms)
{
  return (uint32_t)ms_to_ticks(ms);
}

void Platform_DelayMs(uint32_t ms)
{
  if (ms == 0U)
  {
    return;
  }
  if (platform_os_running())
  {
    vTaskDelay(ms_to_ticks(ms));
  }
  else
  {
    HAL_Delay(ms);   /* TIM11 (пріоритет 4) рахує і з піднятим BASEPRI */
  }
}

uint32_t Platform_Millis(void)
{
  return HAL_GetTick();
}

static SemaphoreHandle_t mutex(platform_lock_t which)
{
  if (s_mutex[which] == NULL)
  {
    /* Дві задачі можуть прийти сюди вперше одночасно — створює рівно одна */
    vTaskSuspendAll();
    if (s_mutex[which] == NULL)
    {
      s_mutex[which] = xSemaphoreCreateMutexStatic(&s_mutex_buf[which]);
      vQueueAddToRegistry(s_mutex[which], s_names[which]);
    }
    (void)xTaskResumeAll();
  }
  return s_mutex[which];
}

bool platform_os_lock(platform_lock_t which, uint32_t timeout_ms)
{
  if ((which >= PLATFORM_LOCK_COUNT) || !platform_os_running())
  {
    return true;
  }
  if (xSemaphoreTake(mutex(which), ms_to_ticks(timeout_ms)) == pdTRUE)
  {
    return true;
  }
  s_timeouts[which]++;
  return false;
}

void platform_os_unlock(platform_lock_t which)
{
  if ((which >= PLATFORM_LOCK_COUNT) || !platform_os_running() || (s_mutex[which] == NULL))
  {
    return;
  }
  /* Блокування, пропущене до старту ядра, нічого не взяло — і віддавати нічого */
  if (platform_os_held(which))
  {
    (void)xSemaphoreGive(s_mutex[which]);
  }
}

bool platform_os_held(platform_lock_t which)
{
  return (which < PLATFORM_LOCK_COUNT) && platform_os_running() && (s_mutex[which] != NULL) &&
         (xSemaphoreGetMutexHolder(s_mutex[which]) == xTaskGetCurrentTaskHandle());
}

uint32_t platform_os_lock_timeouts(platform_lock_t which)
{
  return (which < PLATFORM_LOCK_COUNT) ? s_timeouts[which] : 0U;
}
