# I06 — прогони на прошивці ЛР4 main `d62755e` (FreeRTOS)

Стенд I01, 2026-12-10…11, виконав Непорожній. Прошивка `firmware/build/firmware.bin`, `git=d62755e`, `loop=freertos`.
Сценарії з тими самими параметрами, що й для lab3: S1, S2, S3 (+ `TASKS`, `MEM`; аналізатор `docs/captures/S3-rtos.sr`),
#54 (`I54-rtos`, `I54-rtos.sr`), #57 (`I57-rtos`, `I57-rtos.sr`), E2E-01…06, FR-10, UART flood 50/100 Гц, відмова DHT11, BMP180 (FR-15),
I²C (`I2C-fail-rtos.sr`). Контроль вади S3: `S3check-noload-rtos`, `S3check-load-rtos`. FR-14 — ще не виконано.
Зведена таблиця — `docs/lab_4/bench-runs.md`, розділ «I06». Результат кожного прогону — в `<назва>_conditions.md`.

⚠ Знайдена вада: під навантаженням UART 20 Гц зйомка й запис кадру / журналу масово відмовляють
(`S3-rtos`: 8/73 кадрів; `S3check-load-rtos`: 0/15; без навантаження — 15/15).
