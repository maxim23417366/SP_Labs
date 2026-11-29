# Схема задач SmartLock на FreeRTOS (ЛР4, K01)

> Автор: Коваль М. Статус: **погоджено** Колодницьким (драйвери й UART) і Собковичем (метрики, з
> умовами — враховано в §7.1 і §8–§9); затверджує Сюкало. Методичка ЛР4 §4–§5, §10. Основа для K03, K04, H02–H05 і розділу звіту
> «Схема задач».

Прошивка ЛР3, від якої відштовхується схема, — `main` після PR #67 (`fa33f85`), тег `lab3`.
Числа, яких немає в PRD, методичці чи вимірах ЛР3, позначено `TBD_` (правило `docs/tasks.md`): це
стартові значення, їх уточнюють виміри M01/M02 (стеки, heap) і прогони I06.

## 1. Принципи

1. **ISR лише фіксує подію і будить задачу** (методичка §5.2): мітка DWT (`ev_mark`, як у ЛР3) +
   один виклик `…FromISR` + `portYIELD_FROM_ISR`. Жодної логіки FSM, I²C, SPI чи `printf` в ISR.
2. **Пріоритет = жорсткість дедлайну** (deadline-monotonic, §5.1): входи людини й охорони —
   найвищі, довга зйомка — найнижча серед робочих. Мета — зняти обмеження 1–3 з `docs/limitations.md`.
3. **Дані між задачами — копією через черги**; спільна шина — під м'ютексом з тайм-аутом.
4. **Задачі з пріоритетом ≥ 4 не друкують у UART** — лише `Evt_Log` у RAM-кільце (як у ЛР3,
   `docs/superloop.md` §3). Тоді вони ніколи не чекають м'ютекса UART TX (≈ 5 мс на рядок).
   Перевірено за кодом: `sl_fsm.c`, `sl_security.c`, `sl_buttons.c` уже не викликають `printf`.
5. **Усе створюється статично до старту планувальника** (`xTaskCreateStatic`, `xQueueCreateStatic`,
   `xSemaphoreCreateMutexStatic`, `xTimerCreateStatic`): RAM видно в `.bss` і `make mem-report`, heap ОС
   не росте під час роботи (вимога §3 і властивість «пам'ять статична» з `limitations.md`).
6. **Команди, формати логів і `EVT`-імена ЛР3 не змінюються** (`docs/baseline-lab4.md` §5);
   банер — `loop=freertos`.

## 2. Таблиця задач

`configMAX_PRIORITIES = 8` (0…7). Розмір стека — у **словах** (×4 Б). Стартовий стек = (найглибший
ланцюжок задачі з `docs/metrics/memory.md` §2.2 + 256 Б на кадр контексту з FPU і виклики ядра) × 1,5,
округлено вгору до 32 слів. Обробники переривань працюють на окремому стеку MSP, тож їхні кадри до стеків
задач не додаються.

| Задача | Що робить (модуль ЛР3) | Пріоритет | Запуск: період або подія | Ланцюжок ЛР3 | Стек, слів |
|---|---|:-:|---|---:|---:|
| `Tmr Svc` | службова задача ядра: програмні таймери (§3.3) | **7** | команди таймерів | — | 256 (`configTIMER_TASK_STACK_DEPTH`) |
| `buttons` | B1 і 4 кнопки коду: антидребезг, збирання коду (`sl_buttons.c`) | **6** | подія: `qKeys` від EXTI і таймерів антидребезгу | 152 Б | 160 |
| `security` | PIR, геркон з антидребезгом, MPU-6050 → `MOTION` / `TAMPER` / `DOOR_*` (`sl_security.c`) | **5** | період `TBD_PERIOD_SECURITY_US` = 20 мс (`vTaskDelayUntil`) + сповіщення від EXTI PIR / MPU_INT | 288 Б | 224 |
| `fsm` | стани `UNLOCKED / EXIT_DELAY / LOCKED`, серво, запит кадру (`sl_fsm.c`, `sl_camera_link.c`) | **4** | подія: `qFsm` | 136 Б | 160 |
| `cmd` | рядкові команди ЛР3 і однолітерні ЛР2 (`cmd.c`, `bench.c`) | **3** | подія: сповіщення від DMA / IDLE UART; страхувальний тайм-аут `TBD_CMD_POLL_MS` = 10 мс | 1 072 Б | 512 |
| `storage` | журнал у W25Q64, рядки `EVT,id=…` (`sl_journal.c`, `storage.c`) | **3** | подія: `qJournal` | 624 Б | 352 |
| `env` | DHT11 + BMP180, `ENV,…`, `ENV_WARNING` (`sl_env.c`) | **2** | період `TBD_PERIOD_ENV_US` = 2 с (`vTaskDelayUntil`) | 640 Б | 352 |
| `logger` | друк кільця `EVT t_us=…`, `LOAD pct=`, перевірка піків `STACK`/`HEAP` (колишні `uart`-друк і `mem`) | **2** | сповіщення від `Evt_Log` або тайм-аут `TBD_LOGGER_PERIOD_MS` = 10 мс | 560 Б (`mem`) | 320 |
| `camera` | зйомка кадру, запис у W25Q64, `CAM TEST / LOAD / EXPORT` (`camera.c`, `cam_test.c`, `frame_export.c`) | **1** | подія: сповіщення від `fsm` (ID тривоги) або від `cmd` (команда `CAM`) | 664 Б | 352 |
| `IDLE` | простій, частка вільного CPU в run-time stats; WFI — не вмикаємо, доки йдуть виміри | 0 | автоматично | — | 128 (`configMINIMAL_STACK_SIZE`) |

Разом стеки: 2 816 слів = **11 264 Б** (оцінка). Гіпотеза 6 з `limitations.md` — 6–10 КБ. Стартовий
запас свідомо більший: після S3 стеки зменшуються за `uxTaskGetStackHighWaterMark` (M02), у звіті
наводяться обидва числа — «зарезервовано» і «використано».

Що прибирається з робочої збірки: кооперативний диспетчер `sched.c` (K03). Сама таблиця `sched.c` лишається —
лише як джерело статистики (`STAT`, `JITTER`, `POLL`, вікно CPU для `LOAD pct=`): цикл кожної задачі ОС викликає
`Sched_RunTask(idx)`, а `Sched_RunOnce()` потрібен лише хостовим тестам. Під витісненням час виконання в `STAT`
включає час вищих задач, які витіснили цю (відоме обмеження; точний час CPU кожної задачі — блок `TASKS`, M01).
Задача `mem` ЛР3 переходить у `logger` (рядки `STACK`, `HEAP`, `OSHEAP` — формати в `docs/metrics/metrics-spec.md` §3.7;
піки перевіряються раз на `TBD_PERIOD_MEM_US` = 1 с, як у ЛР3). Задача `uart` ділиться на `cmd` (прийом і розбір) і
`logger` (фоновий друк).

### 2.1. Обґрунтування пріоритетів

| Пріоритет | Задача | Вимога PRD / обмеження ЛР3 | Чому саме тут |
|:-:|---|---|---|
| 7 | `Tmr Svc` | FR-03 (15,0 ± 0,1 с), FR-09 (антидребезг) | таймери відміряють 15 с і антидребезг; колбеки лише кладуть подію в чергу (мікросекунди), тому найвищий пріоритет не забирає CPU, але гарантує, що тайм-аут не чекатиме зйомки |
| 6 | `buttons` | FR-09, FR-10 (5/5 кодів), FR-02 (B1); обмеження 1, 2; issue #54 | натискання людини губляться саме тоді, коли їх не встигають забрати (ЛР3: `WRONG_CODE` 2/5); робота — мікросекунди без шин, тож вона нікого не затримує; гіпотеза: реакція B1 max 2 137 мс → ≤ 20 мс |
| 5 | `security` | FR-05, FR-06 (`TAMPER` 3/3), FR-13; обмеження 1, 3, 7; issue #57 | жорсткий період 20 мс (джитер у ЛР3 до 2,9 с); читання MPU 1,56 мс по I²C — тому нижче `buttons`, щоб шина не затримувала натискання |
| 4 | `fsm` | FR-01, FR-03, FR-04, FR-11, FR-13 | споживач подій від задач 5–7: виконується одразу після того, як вони заблокувались, і обробляє чергу пачкою; сама робота коротка (без `printf` і шин); вище за `cmd` і `storage`, щоб LOCK/UNLOCK не чекав друку чи Flash |
| 3 | `cmd` | FR-12; обмеження 5 | розбирає команди під час зйомки — гіпотеза `rx_overrun` 1 → 0 при 100 Гц |
| 3 | `storage` | FR-08, FR-10, FR-13 (записи в W25Q64) | записи можна відкласти на десятки мс, але не на 2 с зйомки; рівний з `cmd` пріоритет — квантування часу між ними (`configUSE_TIME_SLICING 1`) |
| 2 | `env` | FR-14, FR-15 | період 2 с, допуск — секунди; DHT11 ≈ 25 мс і BMP180 ≈ 12 мс блокують, тож задача має поступатися всім, крім камери |
| 2 | `logger` | FR-12, вимірювання (`EVT`, `LOAD`, `STACK`) | друк не має спотворювати виміряні інтервали (як у ЛР3), але має йти й під час зйомки, інакше `EVTLOG dropped` (у S3 ЛР3 — 1 005) |
| 1 | `camera` | FR-07; обмеження 1 | зйомка 1,3–2,1 с + запис 0,85 с — найдовша операція; найнижчий пріоритет, щоб її витісняли всі (між лініями кадру, коли переривання ввімкнені) |

## 3. Механізми взаємодії

### 3.1. Черги і сповіщення

| Механізм | Від → до | Елемент | Глибина | Поведінка при заповненні |
|---|---|---|---:|---|
| `qKeys` (черга) | EXTI B1 і кнопок 1–4, колбек таймера антидребезгу → `buttons` | `key_ev_t` {`src` (B1, K1…K4), `kind` (фронт / стабільно), `t_cyc` DWT} — 8 Б | `TBD_KEYQ_LEN` = 32 | `xQueueSendFromISR` без очікування; невдача → лічильник `key_lost` (той самий, що `Platform_KeyLost()`) |
| `qFsm` (черга) | `buttons`, `security`, `env`, таймер `tmrExitDelay`, `camera` (результат кадру) → `fsm` | `sl_event_t` {`type`, `arg`, `t_cycles`} — 12 Б (`event_queue.h`) | `TBD_EVQ_LEN` = 8 | `xQueueSend(…, 0)`; невдача → `EVQ dropped` (рядок `STATS` без змін) |
| `qJournal` (черга) | `fsm`, `security`, `env`, `camera` → `storage` | `sl_log_rec_t` — 20 Б (`sl_journal.h`) | `TBD_JOURNAL_FIFO_LEN` = 16 | ID запису (`seq`) видає `SmartLock_LogEvent` у критичній секції — він потрібен одразу (зв'язок кадр ↔ тривога); сам запис — копією в чергу; невдача → `JournalDropped` |
| сповіщення `security`, біти | EXTI0 (PIR), EXTI9_5 (MPU_INT) → `security` | `EV_PIR`, `EV_MPU` (`eSetBits`) | — | біт уже стоїть → лічильник `OVR name=pir|mpu` (як `ev_overruns` у ЛР3) |
| сповіщення `camera`, індекс 0 | `fsm` → `camera` | ID тривоги (`eSetValueWithoutOverwrite`) | 1 | зайнято → відмова, як `SmartLock_CameraRequest()` у ЛР3 (`rejected++`) |
| сповіщення `camera`, індекс 1 | `cmd` → `camera` | біти `CAM_TEST`, `CAM_LOAD`, `CAM_EXPORT` | — | `configTASK_NOTIFICATION_ARRAY_ENTRIES = 2` |
| сповіщення `cmd` | DMA1 Stream5 (HT/TC), USART2 IDLE → `cmd` | лічильник (`vTaskNotifyGiveFromISR`) | — | байти лишаються в DMA-кільці 2 048 Б; переповнення → `PLATFORM_UART_LOST`, як у ЛР3 |
| сповіщення `logger` | `Evt_Log` у задачах → `logger` | лічильник | — | кільце `EVT_RING_LEN` = 64; переповнення → `EVTLOG dropped` |

**Реалізація в K03: `qFsm` і `qJournal`.** Окремих черг ядра немає: `App/` лишається без FreeRTOS і придатним для
хостових тестів, тому ті самі властивості дають наявні кільця (`event_queue.c`, `sl_journal.c`, `evt.c`) разом зі
швом `App/app_os.h`. Запис — копія в кільце під короткою критичною секцією `App_CriticalEnter/Exit`
(`taskENTER_CRITICAL`, лише коли планувальник стартував) без очікування, переповнення рахується (`EVQ dropped`,
`JournalDropped`, `EVTLOG dropped`), а після прийнятого запису `App_OsWake` сповіщає споживача: `fsm`, `storage` або
`logger` спить у `ulTaskNotifyTake` із тайм-аутом-страховкою. Та сама секція захищає лічильник `seq` журналу, час
`perf`, вікно CPU в `sched.c` і слоти результату камери (`sl_camera_link.c`). Друк (`printf`) і шини — поза секціями.

**Результат кадру.** У ЛР3 `camera.c` викликає `SmartLock_OnCameraResult()` напряму. У ЛР4 таблицю
зв'язків `sl_camera_link.c` змінює лише `fsm`: `camera` кладе результат у `qFsm` (новий тип події),
щоб у таблиці був один власник і не знадобився ще один м'ютекс. Деталі — K04.

**Event groups** не використовуються: немає вимоги «чекати комбінацію подій»; порядок старту задає
те, що всі об'єкти й задачі створюються до `vTaskStartScheduler()` (§5).

### 3.2. Взаємне виключення

| Ресурс | Хто користується | Механізм | Тайм-аут | Найдовше утримання (ЛР3) | Ризик |
|---|---|---|---|---|---|
| I²C1 (MPU-6050, BMP180, LSM303D) | `security` (5), `env` (2), `cmd` (стендові команди) | м'ютекс `mI2c` | `TBD_I2C_MUTEX_MS` = 30 | BMP180 12,0–12,7 мс; зависла шина ≈ 26 мс на звернення (лог 15) | інверсія `env` → `security`: пом'якшує успадкування пріоритету; щоб утримання було коротшим, BMP180 відпускає м'ютекс на час перетворення (H02) |
| SPI2 (W25Q64: журнал і кадри) | `storage` (3), `camera` (1), `cmd` (`CAM LOAD`, дамп журналу) | м'ютекс `mSpi` | `TBD_SPI_MUTEX_MS` = 100 | стирання сектора 63,4–64,0 мс (datasheet — до 400 мс); запис кадру 0,85 с | `camera` бере м'ютекс **на сторінку** (≈ 2 мс) або сектор, а не на весь кадр, — інакше журнал чекав би 0,85 с; очікування готовності Flash — `vTaskDelay(1)`, а не активне опитування (H02) |
| USART2 TX (`printf`) | `cmd`, `storage`, `env`, `logger`, `camera` | м'ютекс `mUartTx` на рядок | `portMAX_DELAY` (утримувачі — лише задачі ≤ 3) | ≈ 86,8 мкс × символ, рядок ≈ 5 мс; `STATS` ≈ 0,12 с | `FATAL …` з хуків друкує без м'ютекса (система вже зупинена) |
| кільце `EVT` (`evt.c`) | усі задачі | `taskENTER_CRITICAL` на запис (мікросекунди) | — | — | — |
| лічильник `seq` журналу, статистика `perf` | кілька задач, читає `cmd` (`STATS`) | `taskENTER_CRITICAL` | — | — | — |

Камера налаштовується по SCCB (окремі GPIO), яким користується лише `camera`, — м'ютекс не потрібен.
DHT11 — окремий GPIO, теж без м'ютекса.

### 3.3. Програмні таймери

| Таймер | Тип | Тривалість | Колбек | Вимога |
|---|---|---|---|---|
| `tmrExitDelay` | одноразовий | 15 000 мс (`pdMS_TO_TICKS`) | подія «відлік завершено» в `qFsm` | FR-03, FR-13 |
| `tmrKeyDeb[5]` (B1, K1…K4) | одноразовий, перезапуск на кожен фронт | `TBD_BTN_DEBOUNCE_MS` = 20 мс | `{src, стабільно}` у `qKeys` | FR-02, FR-09; K06 (issue #54) |
| `tmrCodeTimeout` | одноразовий | `TBD_CODE_TIMEOUT_MS` = 5 000 мс | «тайм-аут коду» в `qKeys` | FR-09 |

`configTIMER_QUEUE_LENGTH = TBD 10`. Антидребезг геркона (`TBD_DOOR_DEBOUNCE_MS` = 100) і об'єднання
серії PIR (`TBD_PIR_MIN_INTERVAL_MS`) лишаються на періоді `security` (20 мс): ця логіка вже працює
за часом і не потребує окремих таймерів.

**Реалізація в K03: `tmrExitDelay`.** Одноразовий статичний таймер лише будить `fsm` (не кладе подію). Після кожного
проходу `fsm` бере з `SmartLock_FsmExitDelayRemainingMs()` залишок відліку: якщо він ненульовий — перезапускає таймер
на цей залишок (`xTimerChangePeriod`), інакше зупиняє. Відлік лишається в FSM за `Platform_Millis()`, тож зсув на 1 мс
між тіком HAL (TIM11) і тіком ОС (SysTick) нешкідливий: недочекану мілісекунду `fsm` відрахує новим залишком.
`tmrKeyDeb` і `tmrCodeTimeout` — K06.

Роздільна здатність усіх тайм-аутів — 1 тік (1 мс). FR-03 вимагає ± 100 мс, гіпотеза ЛР3 — ± 2 мс.

## 4. Переривання

`NVIC_PRIORITYGROUP_4`, `configMAX_SYSCALL_INTERRUPT_PRIORITY = 5`: усі переривання, що викликають
API ядра, мають пріоритет **числом ≥ 5** (методичка §4.10). Зараз EXTI мають пріоритет 0
(`Core/Src/gpio.c:164–170`, `Platform/platform_io.c:118–120`) — K02 виставляє 5.

| Переривання | Джерело (пін) | NVIC | Що робить ISR | Кого будить і чим |
|---|---|:-:|---|---|
| EXTI0 | PIR (PA0), фронт | 5 | мітка DWT (`ev_mark`) | `security`: `xTaskNotifyFromISR(EV_PIR, eSetBits)` |
| EXTI1 | кнопка 2 (PA1) | 5 | — | `buttons`: `xQueueSendFromISR(qKeys)` |
| EXTI4 | кнопка 3 (PA4) | 5 | — | `buttons`: `xQueueSendFromISR(qKeys)` |
| EXTI9_5 | MPU_INT (PB5) | 5 | мітка DWT | `security`: `xTaskNotifyFromISR(EV_MPU, eSetBits)` |
| EXTI9_5 | кнопки 4 (PA7) і 1 (PA9) | 5 | — | `buttons`: `xQueueSendFromISR(qKeys)` |
| EXTI9_5 | VSYNC камери (EXTI8) | 5 | лише `vsync_count++` | нікого (API ядра не викликає) |
| EXTI15_10 | B1 (PC13), спад | 5 | мітка DWT | `buttons`: `xQueueSendFromISR(qKeys)` |
| DMA1_Stream5 | USART2_RX, HT / TC | 15 (як у ЛР3, `UART_RX_DMA_IRQ_PRIO`) | — | `cmd`: `vTaskNotifyGiveFromISR` |
| USART2 (нове) | IDLE лінії | 15 | зняти прапорець IDLE | `cmd`: `vTaskNotifyGiveFromISR` (короткі команди не чекають HT при 1 024 Б) |
| SysTick | ядро | 15 (`configKERNEL_INTERRUPT_PRIORITY`) | тік ОС | розблоковує задачі за часом |
| PendSV, SVCall | ядро | 15 | перемикання контексту / старт | — |
| TIM11 (нове) | timebase HAL | 4 | `HAL_IncTick()` | нікого: API ядра не викликає, тож може бути вище за межу 5 і не маскується критичними секціями ядра |

**Реалізація в K03.** `HAL_GPIO_EXTI_Callback` (`platform_io.c`) лишає `ev_mark` і `key_edge` як у ЛР3 (від них залежать
`*_lat`) і далі викликає слабку `Platform_IrqWake(src)`, де `src` — `PLATFORM_IRQ_B1`, `_KEY`, `_PIR`, `_MPU_INT`. Сильна
версія в `Core/Src/app_rtos.c` ставить біт `1 << src` сповіщенням `xTaskNotifyFromISR(eSetBits)` задачі `buttons` (B1,
кнопки коду) або `security` (PIR, MPU_INT). Поки K06 не додала `qKeys`, `buttons` забирає завершені натискання з
`Platform_TakeKey()`, як у ЛР3, а сповіщення лише скорочує очікування в межах періоду 10 мс.

Після кожного `…FromISR` — `portYIELD_FROM_ISR(woken)`: якщо розбуджена задача вища за поточну,
вона отримує процесор одразу після виходу з переривання.

**MPU_INT.** У ЛР3 переривання в самому MPU-6050 не ввімкнене (на PB5 завжди 0), `TAMPER` виявляється
опитуванням `security` раз на 20 мс. Схема лишає для нього місце; чи вмикати переривання датчика —
у межах issue #57 (H04, Колодницький).

### 4.1. Ділянки з вимкненими перериваннями

Це не змінює ОС (обмеження 4 у `limitations.md`), але тепер впливає й на тік ОС:

| Де | Тривалість | Наслідок для ОС | Хто вирішує |
|---|---|---|---|
| `Platform_Dht11Capture()`, `__disable_irq` | ≈ 4–5 мс раз на 2 с | до 4 тіків загублено (у `SysTick` лише один відкладений запит) | H02 |
| `camera_dvp.c:172–174`, маскування на лінію кадру (`irq_lock_per_line`) | ≈ 1,7 мс на лінію (з картки K04, ще не виміряно), 120 ліній | до 1 тіка на лінію, тобто орієнтовно до ~120 мс відставання часу ОС за кадр | K04 |

Перевірка: різниця `xTaskGetTickCount()` і DWT до і після зйомки (лічильник тіків, картка K04). Якщо
відставання є, K04 скорочує вікно маскування або обґрунтовує його тут. FR-03 це зачіпає, лише якщо
зйомка припаде на `EXIT_DELAY`: за PRD кадр знімається в `LOCKED`.

## 5. Старт

1. `main()` → HAL, тактування 96 МГц, timebase HAL на TIM11 (K02), `MX_*_Init`.
2. `App_Init()` як у ЛР3: банер `BUILD,…,loop=freertos` (ім'я циклу дає `App_LoopName()`: у прошивці — сильна версія з
   `app_rtos.c`, у хостових тестах — слабка `superloop`), `Platform_BringUp()`, ініціалізація датчиків,
   self-test (≈ 1,3 с, з `HAL_Delay` — ще до планувальника, тож TIM11 уже працює).
3. `AppRtos_Start()`: статичні черги, м'ютекси, таймери, задачі з таблиці §2 → `vTaskStartScheduler()`.
4. Після старту ядра `HAL_Delay` у задачах не використовується (замінюється на `vTaskDelay`, H02).

## 6. Діаграма взаємодії

```mermaid
flowchart LR
  subgraph ISR["Переривання (NVIC 5 / 15)"]
    EXB1["EXTI15_10<br/>B1"]
    EXK["EXTI1 / 4 / 9_5<br/>кнопки 1–4"]
    EXPIR["EXTI0<br/>PIR"]
    EXMPU["EXTI9_5<br/>MPU_INT"]
    DMA["DMA1_Stream5 + USART2 IDLE<br/>UART RX"]
  end

  TMR["Tmr Svc (7)<br/>tmrExitDelay 15 с<br/>tmrKeyDeb 20 мс<br/>tmrCodeTimeout 5 с"]
  BTN["buttons (6)"]
  SEC["security (5)<br/>20 мс"]
  FSM["fsm (4)"]
  CMD["cmd (3)"]
  STO["storage (3)"]
  ENV["env (2)<br/>2 с"]
  LOG["logger (2)"]
  CAM["camera (1)"]

  I2C[("mI2c<br/>I²C1")]
  SPI[("mSpi<br/>SPI2 W25Q64")]
  UTX[("mUartTx<br/>USART2 TX")]

  EXB1 -- qKeys --> BTN
  EXK -- qKeys --> BTN
  EXPIR -- "notify EV_PIR" --> SEC
  EXMPU -- "notify EV_MPU" --> SEC
  DMA -- notify --> CMD

  TMR -- "qKeys (debounce, code timeout)" --> BTN
  TMR -- "qFsm (exit delay)" --> FSM
  BTN -- qFsm --> FSM
  SEC -- qFsm --> FSM
  ENV -- qFsm --> FSM
  FSM -- "notify[0] ID тривоги" --> CAM
  CMD -- "notify[1] CAM TEST/LOAD/EXPORT" --> CAM
  CAM -- "qFsm (результат кадру)" --> FSM
  FSM -- qJournal --> STO
  SEC -- qJournal --> STO
  ENV -- qJournal --> STO
  CAM -- qJournal --> STO

  SEC --- I2C
  ENV --- I2C
  STO --- SPI
  CAM --- SPI
  CMD --- UTX
  STO --- UTX
  ENV --- UTX
  LOG --- UTX
  CAM --- UTX
```

## 7. Як перевірити задум (методичка §5.4 → сценарії I06)

| Питання | Метрика | Сценарій | Очікування (гіпотези ЛР3) |
|---|---|---|---|
| натискання не губляться під час зйомки | FR-10 `WRONG_CODE` / `ACCESS_GRANTED`; 20 натискань під час зйомок поспіль | FR-10, K06 | 5/5 і 5/5; 0 втрачених із 20 |
| удар фіксується під час зйомки | E2E-02 `TAMPER` | E2E-02, H04 | 3/3 |
| реакція B1 не залежить від зйомки | `btn_b1_press` → `btn_b1_handled` max, аналізатор PC13 → PB1 (§7.1, п. 1) | S3 | ≤ 20 мс |
| `security` тримає період під час зйомки | `JITTER name=security` max, `missed` (§7.1, п. 3) | S3 | ≤ 20 мс, пропуски ≈ 0 |
| `env` з `mI2c` не ламає період `security` | `JITTER name=security` у вікні читання BMP180 | S3 | ≤ 13 мс додатково (утримання м'ютекса) |
| `cmd` встигає під потоком | `UART rx_overrun` / `rx_peak` | §6.2, 100 Гц під час `CAM TEST` | 0 / < 1 100 Б |
| запас стеків | `STACK task=<ім'я> reserved=… used=… free=…` (байти) і `STACK task=MSP …` | після S3 | ≥ `TBD_STACK_MARGIN` (наприклад 25 %) у кожній задачі |
| завантаження CPU | `LOAD pct=` (як у ЛР3) і `100 − IDLE` з `TASKS` для довідки (§7.1, п. 2) | S3 | нижче за ЛР3 на час активного очікування |
| відлік 15 с | FR-03 | S2 | 15,000 ± 0,002 с |

### 7.1. Як вимірюємо, щоб числа ЛР3 і ЛР4 можна було порівняти

Погоджено з Собковичем (рев'ю K01). Методика — `docs/baseline-lab4.md` (таблиця «погоджено в рев'ю K01»),
формати рядків — `docs/metrics/metrics-spec.md` §3.7 (визначає M01). Тут — що це означає для схеми задач.

1. **Мітка реакції — та сама точка, що в ЛР3:** момент, коли задача **забрала** подію від ISR, до
   антидребезгу (у ЛР3 — `take()` в `app_tasks.c`). У ЛР4:
   * `buttons` — одразу після `xQueueReceive` з `qKeys` для фронту, **до** запуску `tmrKeyDeb`
     (`btn_b1_handled`, імпульс PB1 `PROBE_REACT`);
   * `security` — одразу після пробудження сповіщенням `EV_PIR` (`pir_handled`, PB1).

   Якщо ставити мітку після таймера антидребезгу, реакція B1 стане штучно ≥ 20 мс і рядок порівняння
   буде некоректним.
2. **`LOAD pct=`** рахується так само, як у ЛР3: сума тривалостей робочих задач за вікно 1 с (без ядра й
   ISR). Поруч друкується `100 − IDLE` з run-time stats (з ядром і ISR) — лише для довідки. У порівняльній
   таблиці — перший спосіб.
3. **`JITTER` / `missed`** — той самий код, що `note_jitter` у ЛР3 (`jitter = dt − period`, пропуск, якщо
   `dt > 2 × period`); мітка ставиться одразу після `vTaskDelayUntil` (методичка §6.1). Для періодичних
   задач: `security` (20 мс), `env` (2 с).
4. **Імена в `STAT` / `JITTER`** (для парсера M03 і таблиці M04):

   | ЛР3 | ЛР4 |
   |---|---|
   | `uart` | `cmd` + `logger` |
   | `mem` | `logger` |
   | `loop` | без аналога (Super Loop більше немає) |
   | `buttons`, `security`, `env`, `storage`, `camera`, `fsm` | ті самі імена |
   | — | нові: `Tmr Svc` (парсер: `Tmr_Svc`), `IDLE` — лише в блоці `TASKS` |

5. **Нові рядки ЛР4** — лише додаються до форматів ЛР3 (`metrics-spec.md` §3.7):
   * стек задачі — `STACK task=<ім'я> reserved=… used=… free=…` у **байтах** (той самий regex, що в ЛР3);
   * стек переривань — `STACK task=MSP …` (рядок `STACK` без `task=` лишається рядком ЛР3);
   * heap newlib — `HEAP arena=…` як у ЛР3; heap ОС — окремий рядок `OSHEAP free=… min_ever_free=… total=…`;
   * run-time stats — блок `TASKS_BEGIN … TASKS_END`; трасування — `TRACE_BEGIN … TRACE_END`.

## 8. Відкриті рішення

| № | Питання | Пропозиція | Хто погоджує |
|---|---|---|---|
| 1 | ~~Прийом UART: stream buffer чи DMA-кільце~~ — **вирішено** (Колодницький, рев'ю K02) | DMA-кільце ЛР3 + сповіщення `cmd`: байти не копіюються вдруге, метрики `rx_overrun` / `rx_peak` ті самі, що в базовій лінії ЛР3. Картку H03 виправляє Колодницький | Колодницький (H03) |
| 2 | ~~`JITTER name=buttons`~~ — **вирішено** (Собкович): `buttons` подієва, періоду 10 мс немає | у порівняльній таблиці замість «пропуски `buttons`» — «втрачені натискання» (FR-10, лічильник `key_lost`); реакцію міряє `btn_b1_handled` (§7.1, п. 1) | Собкович (M01) |
| 3 | Розміри стеків, глибини черг, тайм-аути м'ютексів (`TBD_` у §2–3) | стартові значення з цього документа; остаточні — за виміром після S3 | Собкович (M02), Коваль |
| 4 | Маскування переривань на лінію кадру (§4.1) | виміряти відставання тіків; скоротити вікно або обґрунтувати | Коваль (K04), Непорожній (I04) |
| 5 | ~~Пріоритет TIM11 (timebase HAL)~~ — **вирішено** (K02) | 4 (`TICK_INT_PRIORITY`): вище за межу ядра, бо API ядра не викликає | Коваль (K02) |
| 6 | ~~Розширення DWT до 64 біт~~ — **вирішено** (Собкович): переповнення 32 біт кожні 44,7 с при 96 МГц | старші 32 біти — у хуку тіку (`configUSE_TICK_HOOK 1`), а не в `logger`: під навантаженням `logger` може не запускатися довше за 44,7 с. Для run-time stats у S2 (67 хв) — 64-бітний лічильник (`configRUN_TIME_COUNTER_TYPE uint64_t`, §9) | Собкович (M01), Коваль (K02) |
| 7 | ~~Версія FreeRTOS-Kernel~~ — **вирішено** (K02) | V11.3.3 (§9): є `configRUN_TIME_COUNTER_TYPE` і `configKERNEL_PROVIDED_STATIC_MEMORY` | Коваль (K02) |
| 8 | Паритет вимірювань (методичка §7.1) | trace-макроси й автоматичний друк `TASKS` — лише в окремих прогонах; у S1–S3 вимкнені прапорцем збірки (§9), інакше накладні витрати вимірювань будуть лише в ЛР4 | Собкович (M01), Коваль (K02) |
| 9 | Службові піни | PB1 `PROBE_REACT`, PB2 `PROBE_CAMERA`, PB12 `PROBE_STORAGE` — як у ЛР3; PB0 (`PROBE_LOOP` ЛР3) у ЛР4 закріплено за M02 (тік / перемикання контексту) | Собкович (M02) |

## 9. Конфігурація ядра (K02, `firmware/Core/Inc/FreeRTOSConfig.h`)

| Параметр | Значення | Чому |
|---|---|---|
| версія FreeRTOS-Kernel, порт | V11.3.3 (submodule `firmware/Middlewares/FreeRTOS`, коміт `8959280`), `portable/GCC/ARM_CM4F` | вимога §3 методички; `git submodule update --init` після клонування |
| heap | `heap_4.c`, `configTOTAL_HEAP_SIZE` = 4 096 Б (перевизначається з make, §9.1) | об'єкти статичні (§1, п. 5), стеки IDLE і `Tmr Svc` дає ядро (`configKERNEL_PROVIDED_STATIC_MEMORY 1`); heap лише як резерв, заповнення — рядок `OSHEAP` (M02) |
| `configTICK_RATE_HZ` | 1000 (перевизначається з make, §9.1) | роздільна здатність 1 мс, як `HAL_GetTick` у ЛР3 |
| `configMAX_PRIORITIES` | 8 | §2 |
| `configUSE_PREEMPTION` / `configUSE_TIME_SLICING` | 1 / 1 | §2.1 (`cmd` = `storage`, `env` = `logger`) |
| `configSUPPORT_STATIC_ALLOCATION` | 1 | §1, п. 5 |
| `configTASK_NOTIFICATION_ARRAY_ENTRIES` | 2 | §3.1 (`camera`) |
| `configUSE_TIMERS`, `configTIMER_TASK_PRIORITY`, `configTIMER_TASK_STACK_DEPTH` | 1, 7, 256 | §3.3 |
| `configMAX_SYSCALL_INTERRUPT_PRIORITY` | 5 | §4 |
| run-time stats, stack overflow, хуки | за карткою K02 і методичкою §4.11, §6.2 | M01 |
| `configUSE_TICK_HOOK` | 1 | розширення DWT до 64 біт (§8, рішення 6) |
| `configRUN_TIME_COUNTER_TYPE` | `uint64_t` | run-time stats без переповнення у S2 (67 хв) |
| прапорець збірки трасування `SL_RTOS_TRACE` | 0 у S1–S3 | паритет вимірювань з ЛР3 (§8, рішення 8); макроси трасування під ним додає M01 |
| `configUSE_NEWLIB_REENTRANT` | 0 | `printf` викликається лише під `mUartTx` (§3.2), тож виклики newlib послідовні; 1 додало б структуру `_reent` у TCB кожної задачі. Перевірити в K03, коли друкуватимуть кілька задач |
| `_Min_Stack_Size` (MSP) | 4 096 Б, як у тегу `lab3` | у першій збірці не змінювати, доки не виміряно `STACK task=MSP` (порівняння пам'яті з ЛР3) |
| `configCHECK_FOR_STACK_OVERFLOW`, `configUSE_MALLOC_FAILED_HOOK`, `configASSERT` | 2 (перевизначається з make, §9.1), 1, увімкнено | хуки в `Core/Src/app_rtos.c` друкують `FATAL stack_overflow task=…`, `FATAL malloc_failed …`, `FATAL assert file=… line=…` прямо в регістри USART2 з вимкненими перериваннями й зупиняють МК |
| обробники ядра | `SVC_Handler`, `PendSV_Handler`, `SysTick_Handler` — функції порту через `#define` | порт перевіряє це при старті (`configCHECK_HANDLER_INSTALLATION 1`); у `stm32f4xx_it.c` їх немає, у `firmware.ioc` генерацію вимкнено |
| пріоритети EXTI | 5 (`gpio.c`, `platform_io.c`, `firmware.ioc`) | §4: ISR будитимуть задачі; DMA1_Stream5 — 15, як у ЛР3 |

### 9.1. Параметри для збірок сценаріїв ОС (H05)

`configTICK_RATE_HZ`, `configTOTAL_HEAP_SIZE` і `configCHECK_FOR_STACK_OVERFLOW` (як і `SL_RTOS_TRACE`) обгорнуті в
`#ifndef`: збірки сценаріїв H05 задають їх через `-D…` з make (наприклад, тік 100 Гц, малий heap, без контролю стеку).
Без `-D` діють типові значення з таблиці вище — саме з ними проганяються S1–S3.

**Збірка K03.** Перехідні задачі K02 (`superloop`, `blink`) замінено задачами з §2 (`Core/Src/app_rtos.c`): цикл
кожної — «чекати подію або тайм-аут → `AppTasks_*Pass()` (K03, `App/app_tasks.c`)». Пріоритети, стеки й тайм-аути —
`Core/Inc/app_rtos_cfg.h`, кожне значення під `#ifndef` для `-D…` (§9.1). Поведінка, команди й логи — як у ЛР3;
рядок `STACK` ЛР3 міряє стек MSP — ініціалізацію до старту ядра й переривання. `camera` у K03 — період 10 мс на
пріоритеті 1; сповіщення від `fsm` і м'ютекс SPI на сторінку додає K04, `buttons` на `qKeys` і таймери антидребезгу — K06.

### 9.2. Точки розширення для H05 і M02

Два слабких порожніх хуки в `Core/Src/app_rtos.c` (оголошені в `app_rtos.h`), щоб інші картки не правили цей файл:

| Хук | Де викликається | Для кого |
|---|---|---|
| `void OsScenario_Start(void)` | після створення всіх об'єктів, до `vTaskStartScheduler()` | H05: сценарії ОС (додаткові задачі, інші параметри) у власному файлі |
| `void AppRtos_TickExtra(void)` | у кінці `vApplicationTickHook()` (ISR тіку, NVIC 15) | M02 / H05: імпульс тіку на PB0, трасування; без API ядра |

Також H05 і M02 підміняють значення з `app_rtos_cfg.h` ключами `-D…` (`PRIO_*`, `TBD_STACK_*_WORDS`, `TBD_CMD_POLL_MS`,
`TBD_LOGGER_PERIOD_MS`).
