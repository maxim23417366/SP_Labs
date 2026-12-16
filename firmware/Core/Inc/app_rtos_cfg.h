/**
  ******************************************************************************
  * @file    app_rtos_cfg.h
  * @brief   ЛР4 (K03): пріоритети, стеки й тайм-аути задач (docs/rtos-design.md §2).
  *          ЛР5 (K06): задач ЛР4 немає — лишилися стеки AO (bsp.c), пріоритети задач
  *          сценаріїв ОС (os_scenario.c) і параметри вікна зйомки.
  *
  *          Кожне значення обгорнуте в #ifndef: збірки сценаріїв H05 задають свої
  *          через -D… з make (наприклад, інші пріоритети або менший стек), не
  *          редагуючи вихідники. Стеки — у словах (×4 Б). Значення з префіксом
  *          TBD_ — стартові; уточнюють виміри M02 після S3.
  ******************************************************************************
  */
#ifndef APP_RTOS_CFG_H
#define APP_RTOS_CFG_H

/* Пріоритети ЛР4 — для задач сценаріїв ОС (os_scenario.c; Tmr Svc — 7 лише з OS_SCENARIO) */
#ifndef PRIO_FSM
#define PRIO_FSM                 4U
#endif
#ifndef PRIO_STORAGE
#define PRIO_STORAGE             3U
#endif
#ifndef PRIO_CAMERA
#define PRIO_CAMERA              1U
#endif

/* Стеки, слів */
#ifndef TBD_STACK_BUTTONS_WORDS
#define TBD_STACK_BUTTONS_WORDS  160U
#endif
#ifndef TBD_STACK_SECURITY_WORDS
#define TBD_STACK_SECURITY_WORDS 352U   /* K06: + нагляд за MPU-6050 з AoLog (vsnprintf); ЛР4 — 224 */
#endif
#ifndef TBD_STACK_ENV_WORDS
#define TBD_STACK_ENV_WORDS      352U
#endif
#ifndef TBD_STACK_CAMERA_WORDS
#define TBD_STACK_CAMERA_WORDS   352U
#endif

/* Стенд K04: 1 — після кожної зйомки друкувати «CAM,tickcheck,…» (скільки тіків ОС і HAL
 * втратило маскування переривань і скільки догнано). У S1–S3 — 0, формат логів ЛР3 не чіпаємо. */
#ifndef SL_CAPTURE_TICKCHECK
#define SL_CAPTURE_TICKCHECK     0
#endif

/* camera (K04): пріоритет на час читання ліній кадру. Спокійний (1) нижчий за всі задачі.
 * Виправлення short_frame (стенд, b153f2c: 9–10 коротких ліній у кожному кадрі): на рівні fsm (4)
 * камеру між лініями витісняли buttons (6) і security (5, читання MPU ≈ 1,6 мс), і вона
 * поверталась, коли HREF наступної лінії вже йшов, — лінія коротша. Тепер на час вікна — найвищий
 * пріоритет (як Tmr Svc), а час іншим задачам дає сама камера: між лініями засинає до
 * TBD_CAPTURE_WAKE_MARGIN_US перед наступною лінією. Рівний PRIO_CAMERA вимикає підняття. */
/* ЛР5 (K02): 10 — рівень вікна зйомки AO_TASK_PRIO_CAPTURE (App/ao.h, qp-design.md §6.1), вище за
 * всі AO (Buttons 9, I2cBus 8): на час читання ліній AO Camera інші AO її не перебивають.
 * ЛР4: 7 (#92) */
#ifndef PRIO_CAMERA_CAPTURE
#define PRIO_CAMERA_CAPTURE      10U
#endif

/* camera (K04): за скільки мкс до фронту HREF наступної лінії задача мусить прокинутись зі сну
 * між лініями: тік (вихід з vTaskDelay — на межі тіка), перемикання задач, ISR. Лінія ≈ 1,7 мс,
 * крок ліній ≈ 8,36 мс: при 1000 Гц сон 5 тіків — іншим задачам ≈ 4–5 мс з кожних 8,36. */
#ifndef TBD_CAPTURE_WAKE_MARGIN_US
#define TBD_CAPTURE_WAKE_MARGIN_US  1000U
#endif

#endif /* APP_RTOS_CFG_H */
