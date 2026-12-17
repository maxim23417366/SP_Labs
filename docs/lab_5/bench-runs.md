# ЛР5 — реєстр прогонів на стенді (M04)

Стенд — як у `docs/lab_5/bench-check.md` (M01). Виконавець — Собкович. Методичка ЛР5: §9.1.

## 1. Прошивки

| Прошивка | Тег / збірка | git | Рядок `BUILD` | Звідки `.bin` |
|---|---|---|---|---|
| ЛР3, super loop | тег `lab3` | `fa33f85` | `…,git=fa33f85,…,loop=superloop` | логи ЛР4 (I06), див. §3 |
| ЛР4, FreeRTOS | тег `lab4` | `c273ed1` (код прошивки = `0d4038b`, `bench-check.md` §3.3) | `…,git=c273ed1,…,loop=freertos` | логи ЛР4 і M01, див. §3 |
| ЛР5, QP/C | `main` після K06 | `745c88a` | `…,git=745c88a,…,loop=freertos` | CI-артефакт `firmware-745c88a`, SHA-256 `f4995171acf978716f0e3432016f14ff193964d3fd628cf8487df020a9815b84` |

Усі прогони ЛР5 (S1, M03, M04) — на одному бінарнику `745c88a`. Після нього в `main` додано лише код збірок
сценаріїв H06; у звичайній прошивці він вимкнений (`qp-scenarios.md` §1.1).

`lab=LR3` у `BUILD` — сталий текст для всіх прошивок (`bench-check.md` §3.1). Рядок `loop=` для ЛР5 показує
`freertos`, бо QP/C працює поверх ядра FreeRTOS (порт `ports/freertos`).

## 2. Прогони ЛР5 (QP/C, `745c88a`)

| # | Дата (UTC) | Сценарій | Тривалість | Дії на стенді | Файли | Результат |
|---|---|---|---|---|---|---|
| 1 | 2026-12-16 12:36–12:48 | S1 — простій | 11 хв | UNLOCKED, двері зачинені, PIR накрито; RESET на старті; наприкінці `VER, STATS, MEM, TASKS, QSTAT, PING 1` | `lab_5/logs/S1-qp_*` | **PASS**. За 10 хв лише `DOOR_CLOSED`; помилок I²C, Flash, UART немає; `LOST lines=0 logs=0`; `TASKS` — лише AO + IDLE |
| 2 | 2026-12-16 14:23–14:37 | FR-01…FR-15 (M03), у т. ч. FR-10, відмова BMP180 і I²C (SDA → GND), FORCED_OPEN, `e` | 14 хв | `docs/lab_5/logs/M03_README.md` | `lab_5/logs/M03_E1_*` | **PASS** (15 з 15 FR) |
| 3 | 2026-12-16 14:41–14:45 | FR-13 — очікування дверей | 4 хв | B1 з відчиненими дверима, потім закрити | `lab_5/logs/M03_E2_*` | **PASS** |
| 4 | 2026-12-16 15:07–15:10 | Вимкнення живлення: журнал і кадри | 3 × 1 хв | `d`, `CAM LOAD 1575 / 1577`, `CAM EXPORT` | `lab_5/logs/M03_E4_*`, `M03_F1_*`, `M03_F2_*` | **PASS**. `LOG,SUMMARY valid=1803 damaged=0 order=ok`; кадри декодовано, CRC збігся |
| 5 | 2026-12-17 14:21–14:34 | **S3** — найгірший | 13 хв | B1 → LOCKED (MARK); 31 тривога (PIR / удар по GY-521), під час зйомки — B1 (25 натискань); UART `mixed` 20 Гц; `--end STATS,MEM,TASKS,QSTAT` | `metrics/M04_qp_745c88a/S3-qp_*` | **PASS**. 31 кадр, `capture_err=0`; `btn_b1_lat` max 0,18 мс; `EVQ dropped=0`, `rx_overrun=0`, `EVTLOG dropped=0`, `LOST 0/0`, журнал `dropped=0`; `IDLE` 87,8 %; надіслано 15 336, PONG 13 496 |
| 6 | 2026-12-17 14:45–14:46 | **UART flood 100 Гц** + `CAM TEST` | 45 с | UNLOCKED, без дій; `--load-rate 100 --load-profile mixed --char-gap 0` (як `flood100-rtos` ЛР4) | `metrics/M04_qp_745c88a/flood100-qp_*` | **PASS**. 100,0 команд/с, надіслано 2892, PONG 2545; `rx_overrun=0`, `cmd_dropped=0`, `LOST 0/0`; `CAM TEST status=ok short=0` |
| — | 2026-12-17 14:42–14:43 | flood 100 Гц пакетами | 45 с | `--load-chunk 25` | `metrics/M04_qp_745c88a/invalid/flood100-qp-chunk_*` | **не зараховано**: 46,8 команд/с у середньому, умови не як у ЛР4 |

## 3. Звідки беруться lab3 і lab4

| Сценарій | ЛР3 (`-lab3`) | ЛР4 (`-rtos`) |
|---|---|---|
| S1 | `metrics/I06_lab3_fa33f85/S1-lab3` | `lab_5/logs/M01_S1_lab4` (тег `lab4`, цей стенд, 2026-12-14) |
| S2 | `metrics/I06_lab3_fa33f85/S2-lab3` | `metrics/I06_rtos_d62755e/S2-rtos` |
| S3 | `metrics/I06_lab3_fa33f85/S3-lab3-r2` | `metrics/H03_0d4038b/S3-h03` (код = тег `lab4`) |
| E2E-01…06 | `metrics/I06_lab3_fa33f85/E2E-0N-lab3` | `metrics/I06_rtos_d62755e/E2E-0N-rtos` |
| FR-10 | `metrics/I06_lab3_fa33f85/FR-10-lab3` | `metrics/I06_rtos_d62755e/FR-10-rtos` |
| Відмова DHT11 | `metrics/I06_lab3_fa33f85/DHT-fail-lab3` | `metrics/I06_rtos_d62755e/DHT-fail-rtos` |
| Відмова I²C | — | `metrics/I06_rtos_d62755e/I2C-fail-rtos` |
| UART flood 50 / 100 Гц | `metrics/I06_lab3_fa33f85/flood50-lab3`, `flood100-lab3` | `metrics/I06_rtos_d62755e/flood50-rtos`, `flood100-rtos` |

Прогони `I06_*` — день прогонів ЛР4 (2026-12-10) на цьому самому стенді; `d62755e` на один коміт раніший за
тег `lab4` (H03 — вивід UART через переривання), тому часові метрики ЛР4 беремо з `S3-h03` і `M01_S1_lab4`,
а функціональні (втрати, FR, відмови) — з `I06_rtos_d62755e`.

## 4. Відхилення від §9.1 

* Умову «три прошивки в один день» не виконано: lab3 і lab4 — з прогонів ЛР4 і M01 на тому самому стенді (§3).
* S2 (≥ 60 хв) для QP/C не проганявся. FR-03 — з M03 (6 × 15 001 мс). Рядок «тривала робота ≥ 60 хв»
  у таблиці §9.4 — без прогону: уся пам'ять AO статична, `OSHEAP` не використовується, у S1 і S3 витоків немає.
* Логічний аналізатор не використовувався. Часові метрики — за DWT (`EVT t_us=…`); точність DWT на цьому
  стенді підтверджена порівнянням з аналізатором у ЛР3 (`metrics/dwt-vs-analyzer.md`, розбіжність ≤ 5 мкс).
* E2E-01…06 окремими логами `-qp` не знімались; ті самі кроки покриті M03 (§2, № 2–4).
* Відмова BMP180 перевірена через SDA → GND (уся шина I²C), а не від'єднанням модуля.


## 5. Сценарії §9.2 (M05)

Збірки: CI-артефакт `qp-scenarios-fa9b86b` (`main` `fa9b86b`). Логи: `docs/metrics/qp/<збірка>-fa9b86b_*`. 
Прогони скорочені за погодженим планом (1–2,5 хв замість 10 хв і S3), аналізатор не використовувався (PB0, PB12 не вимірювались).

| Сценарій | Збірка | Тривалість | Дії | Результат |
|---|---|---|---|---|
| Інверсія (21) | `QP-21-inversion` | 1,5 хв | без дій | **PASS**: `QP21 done holds=10`; джитер `security` ±1 мс, `missed=0`; очікування `probe` — пари `flash_req` / `flash_done` у лозі |
| Стек (22) | `QP-22-stack` | 0,5 хв | без дій | **PASS**: `env_stack_words=102`, через 2 с `FATAL stack_overflow task=Env`; після сценарію журнал `damaged=0` |
| Голодування A (23) | `QP-23-busy-short` | 1,2 хв | `PING 1` у вікні | **PASS**: `QP23 done windows=10`, без перезапуску; джитер `security` до +100 мс, `missed=10`; `QUEUE Security` 6/12; `Busy` 3,9 % CPU |
| Голодування B (23) | `QP-23-busy-long` | 1 хв | без дій | **PASS**: `FATAL q_error module=qf_port id=630` на 30,2 с (переповнення черги `Security`), перезапуск |
| Тік 1000 Гц (26) | `QP-26-tick1000` | 2,5 хв | B1 → LOCKED, PIR, код | **PASS**: `LOCKED arg=15001`; зйомка 1,54 с; запис кадру 0,91 с; джитер `security` max +29 мс, `missed=1`; `IDLE` 89,1 % |

## 6. Сценарії §9.3 (M06)

Збірки: CI-артефакт `qp-scenarios-fa9b86b`; 37 і 38 — звичайна прошивка `745c88a`. Логи: `docs/metrics/qp/`. 
Прогони скорочені за погодженим планом (міні-S3 3 хв замість S3, 2 хв замість S1, 37 без S2), аналізатор не використовувався.

| Сценарій | Збірка | Тривалість | Дії | Результат |
|---|---|---|---|---|
| 31 A — м'ютекс | `QP-31-mutex` | 3 хв | LOCKED, 6 тривог, UART 20 Гц | **PASS**: очікування шини `Security` max 11,3 мс, avg 1,6 мс (росте під час перетворення BMP180 і зйомки); джитер `security` до +43 мс, `missed=7`; `lock_timeouts=0` |
| 31 B — м'ютекс + `hog` | `QP-31-mutex-inv` | 2 хв | без дій | **PASS (поведінку записано)**: `hog` 24,9 % CPU, очікування max 1,8 мс — без інверсії (м'ютекс FreeRTOS з успадкуванням пріоритету); `Security` 8,2 % CPU (обмін I²C у своїй задачі) |
| 31 C — власник + `hog` | `QP-31-owner-inv` | 2 хв | без дій | **PASS**: `hog` 24,7 % CPU, очікування max 1,67 мс (один обмін), `Security` 0,4 % CPU |
| 32 A — блокування в `Storage` | `QP-32-storage-block` | 3 хв | LOCKED, 10 тривог, UART 20 Гц | **PASS (поведінку записано)**: `QUEUE Storage` max 2/16, `DEFER Storage` 16/17, журнал `dropped=0`; на такому темпі черга тримає |
| 32 B — 5 мс в `I2cBus` | `QP-32-bus-wait` | 2 хв | без дій | **PASS (поведінку записано)**: джитер `security` до +1,5 мс, `missed=0`; `QUEUE I2cBus` 1/8; `err=0` |
| 33 A — кадр одним кроком | `QP-33-capture-one-step` | 2 хв | LOCKED, 6 тривог | **не відтворено**: `pir_trig → cam_cancel` 200,8 мс, `cam_cancel → cam_stopped` 0,7 мс — `CANCEL` приходить під час очікування VSYNC (камера ≈ 1 кадр/с), довгий крок не починається; джитер `security` max +5,8 мс. Потрібен `CAM_TIMEOUT` > ≈ 1,2 с (зміна збірки, H06) |
| 33 B — 30 мс в `Lock` | `QP-33-lock-30ms` | 2 хв | LOCKED, 13 разів B1 | **PASS**: `evq_wait` max 24,7 мс; відлік `LOCKED arg=15025` (+25 мс); `btn_b1_lat` max 2,2 мс |
| 35 B — пул з ISR | `QP-35-pool-isr` | 1 хв | 30 с хаотично кнопки коду | **PASS**: `isr_new_null=39`, без `Q_onError`; `key_lost=0`, `dropped=0`, `irq_lost=0` |
| 36 — неочікувана подія | `QP-36-late-done` | 2 хв | LOCKED, 7 тривог | **PASS**: 7 × `PHOTO_ERR arg=4`, жодного `PHOTO`; `camlink timeouts=7 unknown=7` — усі запізнілі `CAPTURE_DONE` відкинуто |
| 37 — відмова MPU-6050 | звичайна (`QP-37-gy521`) | 2 хв | LOCKED, VCC GY-521 знято на 30 с | **PASS**: `MPU,FAULT` → `MPU,RECOVER,ok`; `MOTION` у вікні працює; час до fault і до відновлення не виміряно (без міток дій) |
| 38 — збій шини | звичайна (`QP-38-i2c-fail`) | 2 хв | SDA → GND 30 с, B1 у вікні | **PASS**: `I2CBUS,state=fault` після 3 помилок; `rejected=1334` без зависань; B1 оброблено (`LOCK_ACTIVATED`); після зняття перемички `serving` за ≈ 0,1 с, MPU відновлено за 1 с. `PING 1` у вікні не надіслано |
| 34 A / B, 35 A | — | — | — | див. §5 (M05) і `flood100-qp` (§2) |
| Тік 200 Гц (26) | `QP-26-tick200` | 2,5 хв | те саме | **PASS**: `LOCKED arg=15006`; запис кадру 2,11 с (опитування Flash 5 мс замість 1 мс); джитер `security` max +40 мс, `missed=2`; `IDLE` 88,1 % |
| Черга (24 → 34 A) | `QP-34-line-assert` | 1 хв | пачки по 50 `PING` кожні 10 с | **PASS**: на кожній пачці `FATAL q_error module=qf_port id=630`, перезапуск |
| Пул (25 → 35 A) | `QP-35-pool-task` | 1 хв | без дій | **PASS**: одразу на старті `FATAL q_error module=qf_dyn id=630 sig=8 name=BUS_DONE`, цикл перезапусків — пул з 1 блоку вичерпано першим обміном I²C |
