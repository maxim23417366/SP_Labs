/**
  ******************************************************************************
  * @file    qp_scenario.c
  * @brief   ЛР5 (H06): збірки сценаріїв QP/C (docs/lab_5/qp-scenarios.md §1).
  *
  *          Кожен сценарій вмикається лише у своїй збірці: make build QP_SCENARIO=N
  *          [QP_VARIANT=A|B] (кореневий Makefile задає -DQP_SCENARIO=N, -DQP_VARIANT_x і
  *          прапорці QP_SCN_… в AO). У звичайній прошивці ЛР5 цей файл порожній, і діє слабка
  *          QpScenario_Start() з bsp.c.
  *
  *          QpScenario_Start() викликає BSP_Run() після старту всіх AO, до QF_run(). Перший
  *          рядок кожної збірки після self-test:
  *              QP_SCENARIO n=<N> var=<A|B|-> log=<ім'я логу> tick_hz=<тік>
  *
  *          Сценарії, яким досить прапорців в AO (тут лише рядок):
  *            22    стек AO Env менший за виміряний (TBD_STACK_ENV_WORDS), рядок QP22
  *            26    тік 1000 / 200 Гц, хук тіку перемикає PB0 (PROBE_LOOP)
  *            32 A  Storage чекає Flash циклом з vTaskDelay(1) в обробнику (QP_SCN_STORAGE_BLOCK)
  *            32 B  I2cBus чекає 5 мс в обробнику запиту (QP_SCN_BUS_WAIT_MS)
  *            34 A  LINE з ISR без запасу (QP_SCN_LINE_ASSERT); черга Console менша за пул LINE
  *            35 A  пул запитів до шин з 1 блоку (QP_SCN_POOL_TINY)
  *          Сценарії 21, 23, 31, 33, 35 B і 36 — окремими кроками (31, 33, 35 B, 36 — після K06).
  ******************************************************************************
  */
#include "bsp.h"

#if defined(QP_SCENARIO)

#include <stdio.h>

#include "app_rtos.h"
#include "app_rtos_cfg.h"
#include "platform.h"

#include "FreeRTOS.h"

#ifndef QP_SCENARIO_NAME
#define QP_SCENARIO_NAME "QP-?"
#endif
#ifndef QP_VARIANT_NAME
#define QP_VARIANT_NAME "-"
#endif

#if (QP_SCENARIO == 22)

static void scenario_start(void)
{
    printf("QP22 env_stack_words=%u\r\n", (unsigned)TBD_STACK_ENV_WORDS);
}

#elif (QP_SCENARIO == 26)

static void scenario_start(void)
{
}

/* Хук тіку (ISR SysTick): кожен тік перемикає PB0 — частоту тіку видно на аналізаторі */
void AppRtos_TickExtra(void)
{
    static uint8_t level;

    level ^= 1U;
    if (level != 0U)
    {
        PROBE_ON(PLATFORM_PROBE_LOOP);
    }
    else
    {
        PROBE_OFF(PLATFORM_PROBE_LOOP);
    }
}

#elif (QP_SCENARIO == 32) || (QP_SCENARIO == 34) || (QP_SCENARIO == 35)

static void scenario_start(void)
{
}

#else
#error "QP_SCENARIO: 22, 26, 32, 34, 35 (docs/lab_5/qp-scenarios.md §1)"
#endif

void QpScenario_Start(void)
{
    printf("QP_SCENARIO n=%d var=%s log=%s tick_hz=%u\r\n", (int)QP_SCENARIO, QP_VARIANT_NAME,
           QP_SCENARIO_NAME, (unsigned)configTICK_RATE_HZ);
    scenario_start();
}

#endif /* QP_SCENARIO */
