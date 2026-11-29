/**
  ******************************************************************************
  * @file    app_rtos.c
  * @brief   ЛР4 (K02): задачі перехідної збірки, хуки ядра, лічильник run-time stats.
  *
  *          Задачі (статичні, docs/rtos-design.md §1, п. 5):
  *            blink      пр. 2  тест ядра: LD2 (PA5) перемикається кожні 500 мс (vTaskDelay)
  *            superloop  пр. 1  App_Loop() ЛР3 без змін — до K03
  *          Пріоритет blink вищий: superloop не блокується (крутить цикл ЛР3), тож
  *          blink отримує процесор лише тому, що витісняє його. Якщо LD2 блимає рівно
  *          з періодом 1 с — витіснення й тік ядра працюють.
  *
  *          Хуки виводять «FATAL …» прямо в регістри USART2 з вимкненими перериваннями:
  *          система вже зламана, тому без printf, HAL і м'ютекса UART.
  ******************************************************************************
  */
#include "app_rtos.h"

#include "main.h"
#include "app.h"

#include "FreeRTOS.h"
#include "task.h"

/* ---- Задачі ------------------------------------------------------------------- */

#define BLINK_PRIO          2U
#define BLINK_PERIOD_MS     500U
#define BLINK_STACK_WORDS   128U

#define SUPERLOOP_PRIO      1U
/* Найглибший ланцюжок Super Loop ЛР3 — 4 136 Б (docs/limitations.md, обмеження 6;
 * docs/metrics/memory.md §2.2) + кадр контексту ядра з FPU. Тимчасово, до K03. */
#define SUPERLOOP_STACK_WORDS  1280U

static StaticTask_t s_blink_tcb;
static StackType_t  s_blink_stack[BLINK_STACK_WORDS];
static StaticTask_t s_superloop_tcb;
static StackType_t  s_superloop_stack[SUPERLOOP_STACK_WORDS];

static void blink_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    HAL_GPIO_TogglePin(LD2_GPIO_Port, LD2_Pin);
    vTaskDelay(pdMS_TO_TICKS(BLINK_PERIOD_MS));
  }
}

static void superloop_task(void *arg)
{
  (void)arg;
  for (;;)
  {
    App_Loop();
  }
}

void AppRtos_Start(void)
{
  TaskHandle_t h;

  h = xTaskCreateStatic(blink_task, "blink", BLINK_STACK_WORDS, NULL, BLINK_PRIO,
                        s_blink_stack, &s_blink_tcb);
  configASSERT(h != NULL);
  h = xTaskCreateStatic(superloop_task, "superloop", SUPERLOOP_STACK_WORDS, NULL,
                        SUPERLOOP_PRIO, s_superloop_stack, &s_superloop_tcb);
  configASSERT(h != NULL);

  vTaskStartScheduler();

  /* Сюди потрапляємо, лише якщо ядру не вистачило heap на IDLE / Tmr Svc */
  configASSERT(0);
  for (;;)
  {
  }
}

/* ---- Лічильник run-time stats: DWT, розширений до 64 біт ---------------------- */

static volatile uint32_t s_rt_hi;     /* кількість переповнень CYCCNT */
static volatile uint32_t s_rt_last;   /* CYCCNT на попередньому тіку */

void AppRtos_RunTimeInit(void)
{
  /* DWT уже ввімкнено в Platform_IoInit() (App_Init); тут лише точка відліку */
  s_rt_hi   = 0U;
  s_rt_last = DWT->CYCCNT;
}

uint64_t AppRtos_RunTimeCounter(void)
{
  uint32_t hi;
  uint32_t last;
  uint32_t now;

  /* Тік може змінити s_rt_hi посеред читання — тоді прочитати ще раз */
  do
  {
    hi   = s_rt_hi;
    last = s_rt_last;
    now  = DWT->CYCCNT;
  } while (hi != s_rt_hi);

  if (now < last)
  {
    hi++;   /* переповнення сталося після останнього тіку */
  }
  return ((uint64_t)hi << 32) | now;
}

/* Тік 1 мс, переповнення CYCCNT — раз на 44,7 с: жодне не пропускається */
void vApplicationTickHook(void)
{
  uint32_t now = DWT->CYCCNT;

  if (now < s_rt_last)
  {
    s_rt_hi++;
  }
  s_rt_last = now;
}

/* ---- FATAL: вивід без переривань, HAL і printf ------------------------------- */

static void fatal_putc(char c)
{
  while ((USART2->SR & USART_SR_TXE) == 0U)
  {
  }
  USART2->DR = (uint8_t)c;
}

static void fatal_puts(const char *s)
{
  while (*s != '\0')
  {
    fatal_putc(*s++);
  }
}

static void fatal_putu(unsigned v)
{
  char buf[10];
  int  n = 0;

  do
  {
    buf[n++] = (char)('0' + (v % 10U));
    v /= 10U;
  } while ((v != 0U) && (n < (int)sizeof buf));
  while (n > 0)
  {
    fatal_putc(buf[--n]);
  }
}

static void fatal_halt(void)
{
  while ((USART2->SR & USART_SR_TC) == 0U)
  {
  }
  for (;;)
  {
  }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
  (void)task;
  __disable_irq();
  fatal_puts("\r\nFATAL stack_overflow task=");
  fatal_puts((name != NULL) ? name : "?");
  fatal_puts("\r\n");
  fatal_halt();
}

void vApplicationMallocFailedHook(void)
{
  __disable_irq();
  fatal_puts("\r\nFATAL malloc_failed free=");
  fatal_putu((unsigned)xPortGetFreeHeapSize());
  fatal_puts("\r\n");
  fatal_halt();
}

void AppRtos_AssertFailed(const char *file, int line)
{
  __disable_irq();
  fatal_puts("\r\nFATAL assert file=");
  fatal_puts((file != NULL) ? file : "?");
  fatal_puts(" line=");
  fatal_putu((unsigned)line);
  fatal_puts("\r\n");
  fatal_halt();
}
