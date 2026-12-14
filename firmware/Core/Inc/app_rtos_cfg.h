/**
  ******************************************************************************
  * @file    app_rtos_cfg.h
  * @brief   ЛР4 (K03): пріоритети, стеки й тайм-аути задач (docs/rtos-design.md §2).
  *
  *          Кожне значення обгорнуте в #ifndef: збірки сценаріїв H05 задають свої
  *          через -D… з make (наприклад, інші пріоритети або менший стек), не
  *          редагуючи вихідники. Стеки — у словах (×4 Б). Значення з префіксом
  *          TBD_ — стартові; уточнюють виміри M02 після S3.
  ******************************************************************************
  */
#ifndef APP_RTOS_CFG_H
#define APP_RTOS_CFG_H

/* Пріоритети: що жорсткіший дедлайн, то вище (Tmr Svc — 7, configTIMER_TASK_PRIORITY) */
#ifndef PRIO_BUTTONS
#define PRIO_BUTTONS             6U
#endif
#ifndef PRIO_SECURITY
#define PRIO_SECURITY            5U
#endif
#ifndef PRIO_FSM
#define PRIO_FSM                 4U
#endif
#ifndef PRIO_CMD
#define PRIO_CMD                 3U
#endif
#ifndef PRIO_STORAGE
#define PRIO_STORAGE             3U
#endif
#ifndef PRIO_ENV
#define PRIO_ENV                 2U
#endif
#ifndef PRIO_LOGGER
#define PRIO_LOGGER              2U
#endif
#ifndef PRIO_CAMERA
#define PRIO_CAMERA              1U
#endif

/* Стеки, слів */
#ifndef TBD_STACK_BUTTONS_WORDS
#define TBD_STACK_BUTTONS_WORDS  160U
#endif
#ifndef TBD_STACK_SECURITY_WORDS
#define TBD_STACK_SECURITY_WORDS 224U
#endif
#ifndef TBD_STACK_FSM_WORDS
#define TBD_STACK_FSM_WORDS      160U
#endif
#ifndef TBD_STACK_CMD_WORDS
#define TBD_STACK_CMD_WORDS      512U
#endif
#ifndef TBD_STACK_STORAGE_WORDS
#define TBD_STACK_STORAGE_WORDS  352U
#endif
#ifndef TBD_STACK_ENV_WORDS
#define TBD_STACK_ENV_WORDS      352U
#endif
#ifndef TBD_STACK_LOGGER_WORDS
#define TBD_STACK_LOGGER_WORDS   320U
#endif
#ifndef TBD_STACK_CAMERA_WORDS
#define TBD_STACK_CAMERA_WORDS   352U
#endif

/* Тайм-аути очікування, мс. Періоди buttons / security / env — TBD_PERIOD_*_US з
 * App/app_config.h (як у ЛР3, щоб порівняння було чесним). */
#ifndef TBD_CMD_POLL_MS
#define TBD_CMD_POLL_MS          10U    /* cmd: страхувальний тайм-аут очікування UART (§2) */
#endif
#ifndef TBD_LOGGER_PERIOD_MS
#define TBD_LOGGER_PERIOD_MS     10U    /* logger: найдовше очікування без Evt_Log (§2) */
#endif
/* TBD_FSM_POLL_MS (fsm: страхувальний запас, коли немає ні подій, ні дедлайнів) — у
 * App/app_config.h: дедлайни fsm обчислює App (AppTasks_FsmWaitMs), а не цей файл. */
#ifndef TBD_CMD_PASSES_PER_WAKE
#define TBD_CMD_PASSES_PER_WAKE  8U     /* cmd: проходів підряд за одне прокидання, далі пауза в 1 тік (D6) */
#endif
#ifndef TBD_STORAGE_POLL_MS
#define TBD_STORAGE_POLL_MS      100U   /* storage: страховка, якщо сповіщення не прийшло */
#endif
/* camera (K04): без періоду — спить на сповіщенні з ID тривоги (TBD_CAMERA_RETRY_MS /
 * TBD_CAMERA_IDLE_MS — в App/app_config.h, їх обирає AppTasks_CameraWaitMs). Індекс сповіщень,
 * власний для camera: індекс 0 лишається лічильним (xTaskNotifyGive / ulTaskNotifyTake) для
 * решти задач і не змішується з числом ID. Потрібно configTASK_NOTIFICATION_ARRAY_ENTRIES > індексу. */
#ifndef CAMERA_NOTIFY_INDEX
#define CAMERA_NOTIFY_INDEX      1U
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
 * TBD_CAPTURE_WAKE_MARGIN_US перед наступною лінією (App_CaptureLineGap). Рівний PRIO_CAMERA
 * вимикає підняття. */
/* ЛР5 (K02): 10 — рівень вікна зйомки AO_TASK_PRIO_CAPTURE (App/ao.h, qp-design.md §6.1), вище за
 * всі AO (Buttons 9, I2cBus 8): поки камера ще задача ЛР4 (до K05 / K06), AO не перебивають її між
 * HREF. ЛР4: 7 (#92) */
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
