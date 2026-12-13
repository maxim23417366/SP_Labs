# Звіт до лабораторної роботи №4

**Проєкт:** SmartLock
**Тема:** реалізація вимог продукту на FreeRTOS: перехід від super loop до задач ОС і кількісне порівняння підходів
**Група:** ІО-34 — Сюкало Д.С., Коваль М.В., Непорожній М.О., Колодницький В.С., Собкович Р.С.

Повний звіт: [Лабораторна робота 4 SmartLock (Google Docs)](https://docs.google.com/document/d/10YpeH92ay6Yf9Ahj9RvzsMLu2b0X-KP4lv11ztmFDJI/edit)

## Прошивки

| Версія | Де в репозиторії |
|---|---|
| ЛР4, FreeRTOS | `main` (цей тег `lab4`) |
| ЛР3, super loop | тег `lab3` |

## Де що лежить

| Розділ звіту | Документ |
|---|---|
| Схема задач, пріоритети, механізми взаємодії, конфігурація ядра | [`rtos-design.md`](rtos-design.md) |
| Порівняльна таблиця ЛР3 / ЛР4, метрики ОС по задачах, сценарії ОС, перевірка гіпотез ЛР3 | [`comparison.md`](comparison.md) |
| Статуси FR-01…FR-15 для обох підходів | [`lab_4/fr-matrix.md`](lab_4/fr-matrix.md) |
| Сценарії ОС і чек-лист прогонів | [`lab_4/os-scenarios.md`](lab_4/os-scenarios.md) |
| Реєстр прогонів на стенді | [`lab_4/bench-runs.md`](lab_4/bench-runs.md) |
| Вартість ОС, метрики складності, формати метрик | [`metrics/os-cost.md`](metrics/os-cost.md), [`metrics/complexity.md`](metrics/complexity.md), [`metrics/metrics-spec.md`](metrics/metrics-spec.md) |
| Логи прогонів обох прошивок | [`metrics/`](metrics/) |
| Записи логічного аналізатора | [`captures/`](captures/) |

## Головний результат

| Метрика (S3, max) | Super loop (ЛР3) | FreeRTOS (ЛР4) |
|---|---|---|
| Реакція на B1 під час зйомки | 2 580 мс | 3,95 мс |
| Реакція на PIR | 2 229,7 мс | 1,56 мс |
| Виконані FR | 8 із 15 | 15 із 15 |

Для SmartLock обрано FreeRTOS: замок реагує на код, удар і рух навіть під час зйомки кадру. Ціна — 21 КБ RAM
(57 % замість 41 %), що для STM32F411 прийнятно.
