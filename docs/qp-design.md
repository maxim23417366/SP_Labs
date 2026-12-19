# Схема активних об'єктів SmartLock на QP/C поверх FreeRTOS (ЛР5, K01)

> Автор: Коваль М. Статус: **погоджено** (PR #107, 14.12.2026): Approval — Сюкало (кожен пріоритет обґрунтовано
> вимогою PRD, кожен м'ютекс ЛР4 має AO-власника), рішення 3–5 з §11 — Колодницький. Методичка ЛР5 §4.2, §4.3, §7.1, §12. Основа для K03–K05,
> H02–H05, I02, L02 і розділу звіту «Схема активних об'єктів».

Від чого відштовхується схема: `main` після PR #105 (`68b259c`), прошивка ЛР4 — тег `lab4`, її схема —
`docs/rtos-design.md`. Числа, яких немає в PRD, методичці чи вимірах ЛР3–ЛР4, позначено `TBD_` (правило
`docs/tasks.md`): це стартові значення, остаточні — за вимірами після S3 (`QSTAT`, `STACK`, I02).

## 1. Принципи (методичка §4.1, як їх застосовано тут)

1. **Задача ЛР4 → AO.** Кожен AO — задача FreeRTOS, яку створює `QActive_start()`; цикл задачі в порті
   `ports/freertos`. Інших прикладних задач немає; `Tmr Svc` зникає разом із програмними таймерами.
2. **AO не блокується.** У `firmware/App` (крім `bsp.c`, `main.c`) немає `vTaskDelay`, `xSemaphore*`, `xQueue*`,
   `*TaskNotify*`, `xEventGroup*`, `xTimer*`, `HAL_Delay` — перевіряє `make ao-check` (H01). Час — лише `QTimeEvt`.
3. **Взаємодія лише подіями.** AO не викликає функцій іншого AO і не читає його даних.
4. **Немає спільних змінних.** Лишаються лише вимірювальні лічильники (`perf`, таблиця `sched`, `DIAG`, `LOST`),
   дозволені п. 4.1.4 — їх перелік у §8.
5. **Кожен спільний ресурс має AO-власника:** I²C1 → `I2cBus`, SPI2/W25Q64 → `Flash`, журнал → `Storage`,
   USART2 TX → `Console`, DVP і буфер кадру → `Camera`, ШІМ серво → `Lock`.
6. **RTC-крок ≤ 1 мс** (рекомендація §3). Відомі винятки й причини — §6.
7. **ISR лише надсилають події** FromISR-варіантами + `portYIELD_FROM_ISR(woken)` (§5.9). Мітки DWT `ev_mark`
   лишаються як у ЛР3–ЛР4: від них залежать `*_lat` у `STATS`.
8. **Уся пам'ять статична:** структури AO, черги, стеки, пули, таблиця підписників, черга відкладених подій.
9. **Команди, формати логів, `EVT`-імена ЛР3–ЛР4 не змінюються** (вимога §3). Нові: `QSTAT` (I02). Банер —
   `loop=qp`.

## 2. Таблиця активних об'єктів

Пріоритет QP = пріоритет задачі FreeRTOS (`FREERTOS_TASK_PRIO(p) = p + tskIDLE_PRIORITY`, `qp_port.h`), більше
число — вищий. `QF_MAX_ACTIVE = 10` (9 AO + запас), `configMAX_PRIORITIES = 11`: рівень 10 не належить жодному AO,
його займає лише задача `Camera` на час читання ліній (§6.1). Стек — у **словах** (×4 Б), стартові значення — стеки
задач ЛР4 з тією самою логікою (`rtos-design.md` §2); за §8.3 методички після S3 зменшуються за виміром.

| Пр. | AO (ім'я задачі) | Що робить (модулі ЛР3–ЛР4) | Запуск | Черга | Стек, слів | Картка |
|:-:|---|---|---|:-:|:-:|---|
| 9 | `Buttons` | B1 і 4 кнопки коду: антидребезг, збирання коду (`sl_buttons.c`) | події з EXTI; `TIMEOUT` антидребезгу / коду | `TBD_` 16 | 160 | K04 |
| 8 | `I2cBus` | **власник I²C1**: MPU-6050, BMP180, LSM303D, OV7670 (SCCB) | `BUS_REQ`; `RECOVER` 10 мс у `fault` | `TBD_` 8 | 224 | H02 |
| 7 | `Security` | PIR, геркон з антидребезгом, MPU-6050 → `MOTION` / `TAMPER` / `DOOR_*` (`sl_security.c`) | `TICK` 20 мс; `PIR`, `MPU_INT` з EXTI; `BUS_DONE` | `TBD_` 8 | 352 (K06: нагляд за MPU-6050, `AoLog`) | K04, K06 |
| 6 | `Lock` | ієрархічна МС замка, серво (ШІМ PA6), запит кадру, події журналу (`sl_fsm.c`, `sl_camera_link.c`) | події від `Buttons`, `Security`; `EXIT_TIMEOUT` 15 с; `CAM_TIMEOUT` | `TBD_` 8 (як `qFsm`) | 160 | K03 |
| 5 | `Flash` | **власник SPI2 / W25Q64**: читання, запис сторінки, стирання сектора, статус | `FLASH_REQ` | `TBD_` 8 | 256 | H03 |
| 4 | `Storage` | **власник журналу** (`seq`, кільце записів у W25Q64, `EVT,id=…`) (`sl_journal.c`, `storage.c`) | `LOG`; `POLL` 1 мс у стані очікування Flash | `TBD_` 16 + defer `TBD_` 16 (як `qJournal`) | 352 | H03 |
| 3 | `Console` | **власник USART2 TX**; прийом рядків, команди ЛР2–ЛР4 + `QSTAT`, друк `EVT` / `LOAD` / `STACK` (`cmd.c`, `bench.c`, logger ЛР4) | `LINE` з ISR; `LOG_LINE`; `TX_POLL` | `TBD_` 16 | 512 | H04, I02 |
| 2 | `Env` | DHT11 + BMP180, `ENV,…`, `ENV_WARNING`, нагляд за MPU / I²C (`sl_env.c`) | `TICK` 2 с; `BUS_DONE`; `CONV` (перетворення BMP180) | `TBD_` 4 | 352 | H05 |
| 1 | `Camera` | **власник DVP і буфера кадру**: OV7670, кадр тривоги по лініях, запис кадру, `CAM TEST / LOAD / REG / SKIP / EXPORT` (`camera.c`, `cam_test.c`, `frames.c`, `frame_export.c`) | `CAPTURE_REQ`, `CAM_CMD`; `CHUNK` собі; `LINE_DUE`, `OP_TIMEOUT` | `TBD_` 8 | 352 | K05 |
| 0 | `IDLE` | простій FreeRTOS, частка вільного CPU у `TASKS` | — | — | 128 | — |

Разом стеки AO: 2 592 слова = **10 368 Б** (ЛР4: 11 264 Б з `Tmr Svc`). Машин станів, що взаємодіють, — 9;
ієрархічні — `Lock` (§5.1) і `Camera`; два і більше стани мають `Lock`, `Buttons`, `Security`, `I2cBus`, `Flash`,
`Storage`, `Env`, `Camera` (вимога §3: ≥ 3).

### 2.1. Обґрунтування пріоритетів

| Пр. | AO | Вимога PRD / обмеження ЛР3–ЛР4 | Чому саме тут |
|:-:|---|---|---|
| 9 | `Buttons` | FR-02 (B1), FR-09, FR-10 (5/5 кодів); ЛР3: `WRONG_CODE` 2/5, реакція B1 до 2,1 с; ЛР4: issue #54 | натискання людини губляться, якщо їх не забрати вчасно; крок — мікросекунди без шин, тож нікого не затримує. Не клієнт `I2cBus`, тому може стояти над ним |
| 8 | `I2cBus` | FR-05, FR-06, FR-14, FR-15, FR-07 (SCCB) | власник вищий за всіх клієнтів (`Security` 7, `Env` 2, `Camera` 1, `Console` 3 — `CAM REG`), §5.8: запит обслуговується одразу, задача середнього пріоритету його не затримає. Обмін ≤ 1,56 мс (MPU 14 Б), тож `Buttons` затримує не більше |
| 7 | `Security` | FR-05, FR-06 (`TAMPER` 3/3), FR-13; обмеження ЛР3 1, 3, 7 | жорсткий період 20 мс (джитер ЛР3 до 2,9 с); вище за `Lock`, бо `Lock` — споживач його подій |
| 6 | `Lock` | FR-01, FR-03 (15,0 ± 0,1 с), FR-04, FR-11, FR-13 | обробляє події від 7–9 одразу після них; кроки короткі (GPIO, ШІМ, пости); вище за `Flash` / `Storage` / `Console`, щоб LOCK / UNLOCK не чекав журналу чи друку |
| 5 | `Flash` | FR-07, FR-08, FR-10, FR-13 (записи у W25Q64) | власник вищий за клієнтів `Storage` 4, `Console` 3, `Camera` 1. Обмін ≤ 0,7 мс (сторінка 256 Б при 3 МГц, лог 14 ЛР3); очікування готовності (1,28 мс сторінка, 63,4–64,0 мс сектор) — у клієнта, не тут |
| 4 | `Storage` | FR-08, FR-10, FR-13 | записи можна відкладати на десятки мс, але не на зйомку; вище за `Console`: у ЛР4 `storage` = `cmd` (3) ділили CPU, у QP пріоритети унікальні — журнал не має чекати довгої команди |
| 3 | `Console` | FR-12; обмеження ЛР3 5 (`rx_overrun`) | **свідомо нижче за клієнтів UART** (§4.3): клієнти не чекають відповіді (`LOG_LINE` без `replyTo`), тож інверсії пріоритетів і очікування власника немає — правило §5.8 «власник вище» обмежує очікування клієнта, а тут очікування нема. Якби `Console` стояла вище, розбір і друк команд (`STATS` ≈ 0,12 с) витісняли б `Lock` і `Storage` |
| 2 | `Env` | FR-14, FR-15 | період 2 с, допуск — секунди; DHT11 ≈ 25 мс (з них 4–5 мс з вимкненими перериваннями) — тому поступається всім, крім камери |
| 1 | `Camera` | FR-07; обмеження ЛР3 1 | найдовша операція (кадр ≈ 1,04 с + запис 0,85 с) — найнижчий пріоритет, її витісняють усі. На час читання ліній — виняток §6.1 |

## 3. Заміна механізмів ЛР4 (методичка §4.2)

| Що було в ЛР4 (`rtos-design.md`) | Що стає в ЛР5 | Де |
|---|---|---|
| 8 задач з циклами (`app_rtos.c`, `AppTasks_*Pass`) | 9 AO з машинами станів, задачі створює `QActive_start()` | §2 |
| `Tmr Svc` (7) і програмні таймери | `QTimeEvt` у хуку тіку `QTIMEEVT_TICK_FROM_ISR` (`vApplicationTickHook`, `bsp.c`); `configUSE_TIMERS` = 0 у прошивці, 1 лише зі сценаріями ОС (`OS_SCENARIO`, `tmrBusy`) — K06 | §7, §8.1 |
| `tmrExitDelay` 15 с (+ перезапуск на залишок) | `Lock.exitTimeout`: `armX(MS(15000))` в entry `exit_delay`, `disarm` в exit | K03 |
| `tmrKeyDeb` (один на найближчий дедлайн) | `Buttons.debounce`: `rearm` на найближчий дедлайн (антидребезг 20 мс / код 5 с) | K04 |
| `vTaskDelayUntil` 20 мс у `security` | `Security.tick`: `armX(MS(20), MS(20))` — періодична подія без накопичення похибки (§5.6) | K04 |
| сітка `env` 1 с / 2 с, `ulTaskNotifyTake` з тайм-аутом | `Env.tick` 2 с; нагляд за I²C — свій `TBD_` період | H05 |
| `vTaskDelay(1)` в очікуванні готовності Flash | стан `waiting_flash` у `Storage` / `storing` у `Camera` з `POLL` 1 мс і `FLASH_REQ{STATUS}` | H03, K05 |
| `vTaskDelay` у BMP180 (перетворення) | стан очікування в `Env` + `CONV` (`TBD_` 5 мс, oss = 0: datasheet 4,5 мс) | H05 |
| `vTaskDelay(n)` камери між лініями | `LINE_DUE` (одноразова часова подія на n тіків до наступної лінії) | K05, §6.1 |
| м'ютекс `mI2c` (тайм-аут 30 мс) | AO-власник `I2cBus`: `BUS_REQ{replyTo}` → `BUS_DONE` | §4.1 |
| м'ютекс `mSpi` (тайм-аут 100 мс) | AO-власник `Flash`: `FLASH_REQ{replyTo}` → `FLASH_DONE` | §4.2 |
| м'ютекс `mUartTx` на рядок | AO-власник `Console`: `LOG_LINE` (готовий рядок у події) | §4.3 |
| м'ютекс `mLog` (`App_LogLock`, журнал у Flash) | AO-власник `Storage`: `LOG`, `LOG_CMD` (`d`, `e`, `z`, `LOG ERASE` від `Console`) | §4.4 |
| черга `qFsm` (кільце `event_queue.c` + `App_OsWake`) | пряме надсилання в чергу `Lock` (статичні події `LOCK_REQ`, `MOTION`, …) | §5 |
| черга `qJournal` (кільце `sl_journal.c`) | `LogEvt` (динамічна) у чергу `Storage`; `seq` і `LOG_ID` — одразу, сам запис у Flash чекає в `deferQ` (`QActive_defer` / `QActive_recall`) | §4.4 |
| кільце фронтів кнопок `key_edges.c` (ISR → `buttons`) | `KeyEdgeEvt` з `Q_NEW_X_FROM_ISR` + `QACTIVE_POST_X_FROM_ISR`; без місця — статична `KEYn_BURST` (пачка, як K06 ЛР4) | §5.2 |
| сповіщення `security` `EV_PIR` / `EV_MPU` (`eSetBits`) | статичні `PIR`, `MPU_INT` з `QACTIVE_POST_FROM_ISR` | §5.2 |
| сповіщення `cmd` від DMA / IDLE UART | `LineEvt` (рядок команди) з ISR, `QACTIVE_POST_X_FROM_ISR` з запасом | H04 |
| сповіщення `logger` від `Evt_Log` + кільце `EVT` | `LOG_LINE` до `Console` | H04 |
| сповіщення `camera` (індекс 1, ID тривоги) + слот `s_req` | `CAPTURE_REQ{alarm_id}` до `Camera`; камера зайнята командою `CAM …` або буфер експортується — запит чекає (`QActive_defer`, один); кадр попередньої тривоги ще йде або один уже чекає — `CAPTURE_DONE{REJECTED}`; тайм-аут 10 с у `Lock` — `CANCEL` | K05 |
| `SmartLock_OnCameraResult()` (виклик з `camera` у критичній секції) | `CAPTURE_DONE{alarm_id, frame_id, status}` до `Lock` | K03, K05 |
| прапорець `CamTest_BusyEnter/Exit` (буфер кадру) | стани `Camera` (`idle` / `busy`: `configuring`, `settling`, `capturing`, `flashing`, `reg`): команда в `busy` → `CAM,busy,…,reason=capture`; експорт кадру — `FrameExport_Busy()` в `idle` | K05 |
| прапорець вікна зйомки `App_CaptureActive()`, перевірка `Platform_CameraWindowActive()` у DHT11 | публікація `CAPTURE_WIN_OPEN` / `CAPTURE_WIN_CLOSE`; `Env` у вікні відкладає `TICK` | §6.1 |
| підняття пріоритету `camera` до 7 (`PRIO_CAMERA_CAPTURE`, #92) | те саме, але через шов вікна зйомки (`CaptureGate_Begin/End` → `App_CaptureBegin/End`, `app_rtos.c`) — **виняток** §6.1 | §6.1 |
| `App_CriticalEnter` для `seq` журналу | `seq` — приватне поле `Storage` | §4.4 |
| `App_CriticalEnter` для `perf` / `sched` / `DIAG` | лишається: вимірювальні лічильники (виняток п. 4.1.4) | §8 |
| змінна режиму FSM (`s_state`) і прапорці (`s_exit_wait_door`, …) | стани `Lock`: `unlocked`, `locking{exit_delay, waiting_door}`, `locked{armed, alarm}` | §5.1 |

## 4. AO-власники ресурсів

Спільне для всіх власників: **один запит у польоті на клієнта** (клієнт чекає `…_DONE` у своєму стані й нового
запиту не шле), тож черга власника не переповнюється, поки її довжина ≥ кількості клієнтів, а найдовше очікування
клієнта ≤ сума обмінів інших клієнтів, що стоять попереду (§5.8). Відповідь — динамічна подія на `replyTo`, зокрема
з помилкою: ніхто не чекає вічно.

### 4.1. `I2cBus` (I²C1, 100 кГц) — H02

| | |
|---|---|
| Пристрої | MPU-6050 (0x68), BMP180 (0x77), LSM303D (0x1D), OV7670 SCCB (0x21) |
| Клієнти | `Security` (MPU 14 Б кожні 20 мс), `Env` (BMP180, нагляд), `Camera` (SCCB під час налаштування), `Console` (`CAM REG`, стендові команди ЛР2) — 4, черга 8 |
| Запит | `BusReqEvt {QEvt; QActive *replyTo; uint8_t op (WRITE / READ / WRITE_READ / SCCB_W / SCCB_R); uint8_t addr; uint8_t reg; uint8_t len (≤ 14); uint16_t tag; uint8_t wr[4]}` |
| Відповідь | `BusDoneEvt {QEvt; uint16_t tag; uint8_t status (dev_status_t); uint8_t len; uint8_t rd[14]}` — дані копією в події, спільного буфера немає |
| Стани | `serving` (обмін на запит, один за крок) → після `TBD_` 3 збоїв поспіль → `fault`: `Platform_I2cRecover()` (є в ЛР4, `platform_bus.c`), `RECOVER` кожні 10 мс, усі запити в `fault` — одразу `BUS_DONE{BUS}`; успішне відновлення → `serving` (сценарій 9.3.8) |
| Обмін | ≤ 1,56–1,57 мс (MPU 14 Б, лог 13 ЛР3); BMP180 — лише запис команди / читання 2–3 Б, перетворення (4,5 мс) чекає `Env` у своєму стані; зависла шина — до ≈ 26 мс на виклик (лог 15) → саме тому `fault` після 3 спроб, а не повтори |
| Найдовше очікування | оцінка: 3 обміни попереду ≈ 1,6 + 0,5 + 0,3 ≈ 2,4 мс (`TBD_`, вимір — у клієнті від `BUS_REQ` до `BUS_DONE`, I03; ЛР4 — очікування `mI2c`) |

### 4.2. `Flash` (SPI2, W25Q64, 3 МГц) — H03

| | |
|---|---|
| Клієнти | `Storage` (журнал), `Camera` (кадр: 10 стирань + 151 сторінка), `Console` (`CAM LOAD`, дамп журналу — через `Storage` / `Camera`, не напряму, §4.4) |
| Запит | `FlashReqEvt {QEvt; QActive *replyTo; uint8_t op (READ / PROG / ERASE4K / STATUS / JEDEC); uint32_t addr; uint16_t len (≤ 256); uint8_t *buf}` |
| Буфер | вказівник на сторінку **клієнта** з передачею володіння: від `FLASH_REQ` до `FLASH_DONE` клієнт буфер не чіпає (один запит у польоті), тож це не спільна змінна, а передача по протоколу; копія 256 Б у подію подвоїла б пул заради кадру 38 400 Б |
| Відповідь | `FlashDoneEvt {QEvt; uint8_t op; uint8_t status; uint8_t sr1}` — `sr1` для `STATUS` (біт WIP) |
| Стани | `serving` / `fault` (JEDEC ≠ `EF4017` або `TBD_` 3 збої поспіль); у `fault` — одразу `FLASH_DONE{err}` |
| Обмін | ≤ 0,7 мс (кадр SPI сторінки, лог 14 ЛР3). **Готовність після PROG / ERASE не чекає**: клієнт опитує `STATUS` власною часовою подією (`POLL` 1 мс) — шина вільна для інших (§5.8). Кадр SPI (CS↓…CS↑) — як у ЛР4, без витіснення посередині (I06: тайм-аут HAL на витісненому кадрі); у QP це дає сам RTC-крок `Flash` з пріоритетом 5 — нижчі не втрутяться, а вищі (`Buttons`, `I2cBus`, `Security`, `Lock`) можуть; чи лишається `vTaskSuspendAll` навколо кадру (тоді виклик — у `Platform`, не в App) — рішення H03 за виміром |
| Найдовше очікування | ≤ 2 обміни інших клієнтів ≈ 1,4 мс (`TBD_`) проти очікування `mSpi` у ЛР4 (до 64 мс — стирання під м'ютексом) |

### 4.3. `Console` (USART2 TX 115200, RX DMA-кільце 4 096 Б) — H04

| | |
|---|---|
| Клієнти | усі AO: `LogLineEvt {QEvt; uint8_t len; char text[TBD_ 84]}` — рядок форматує відправник (`snprintf` у своєму кроці), `Console` лише копіює в TX-кільце 1 КБ (`uart_tx.c`, передає переривання TXE) |
| Відповідь | немає (`replyTo` не потрібен) — тому пріоритет нижче за клієнтів (§2.1) |
| Переповнення | TX-кільце повне → `QActive_defer` рядків і `TX_POLL` (`TBD_` 2 мс); черга відкладених повна → втрата з лічильником `LOST logs=` (QSTAT); клієнти шлють `LOG_LINE` через `QACTIVE_POST_X` з запасом `TBD_` 2, невдача → той самий лічильник. Вибір для кожного сигналу (Q_onError чи втрата) — H04 (сценарій 9.3.4) |
| Команди | рядок `LINE` → розбір у `Console`; дії інших AO — подіями: `CAM …` → `Camera`, `d`/`e`/`z`/`LOG ERASE` → `Storage`, `STATS`/`MEM`/`TASKS`/`STACK`/`QSTAT` — друкує сама з вимірювальних лічильників (виняток п. 4.1.4) порціями по `TBD_` 8 рядків за крок (`STATS` ≈ 0,12 с одним шматком було б RTC-кроком 120 мс). K06: команди ЛР3–ЛР4 (`STATS [RAW\|RESET]`, `MEM`, `TASKS [RESET]`, `QSTAT [RESET]`, `VER`, `OSCOST CTX`, `TRACE`) виконує старий `Cmd_Execute()` у першому кроці `Console` з перехопленням `printf` у статичний буфер 6 КБ (`Platform_UartCaptureBegin/End`, `console_bridge.c`), далі — по рядку за крок; формат рядків той самий, що в ЛР3–ЛР4. Переповнення буфера — рядок `# output truncated (>N B)` |
| `FATAL` | з `Q_onError` / хуків — друк без черги (система вже зупиняється), як у ЛР4 |

### 4.4. `Storage` (журнал у W25Q64) — H03

| | |
|---|---|
| Клієнти | `Lock` (усі `SL_LOG_*` переходів і тривог), `Security` (`DOOR_*` за рішенням ЛР3), `Env` (`ENV_WARNING`), `Camera` (`PHOTO` / `PHOTO_ERR`), `Console` (`LOG_CMD`) |
| Запит | `LogEvt {QEvt; QActive *replyTo (або NULL); uint8_t type (sl_log_type_t); uint32_t arg; uint32_t ref; uint32_t t_ms; uint32_t t_us}` |
| ID запису | `seq` видає лише `Storage` (у ЛР4 — у критичній секції відправника). **`LOG` приймається одразу в будь-якому стані**: обробник у суперстані `serving` (над `idle` / `writing` / `waiting_flash`) за один крок видає `seq` і, якщо є `replyTo`, відповідає `LOG_ID{seq}`. **Відкладається лише запис у Flash**: подія йде в `deferQ` (`QActive_defer`). Тож `LOG_ID` тривоги чекає лише кроку `Storage` (мікросекунди), а не кінця запису (до ≈ 64 мс стирання сектора, лог 14 ЛР3) — довге очікування Flash лишається в стані опитування `Storage`, як Logger у методичці §5.8 |
| Порядок записів | кожен прийнятий `LOG` проходить через `deferQ` (і в `idle` теж), `idle` в entry повертає одну подію (`QActive_recall`) → `writing`; FIFO черги відкладених = порядок видачі `seq`, тож записаний `seq` = попередній записаний + 1 (окремий лічильник записаних, у подію `seq` не пишеться — вона `const` після надсилання) |
| Немає місця | перед видачею `seq` перевіряється вільне місце в `deferQ`: немає → `seq` не видається, `LOG_ID{SL_LOG_ID_NONE}` (як `SL_LOG_ID_NONE` у ЛР3–ЛР4), `JournalDropped++` |
| Стани | `serving` { `idle` → `writing` (`FLASH_REQ{PROG}`) → `waiting_flash` (`POLL` 1 мс → `FLASH_REQ{STATUS}`, WIP = 0) → `idle` }; `LOG_CMD` (стирання, дамп) — теж через `deferQ`, у черзі записів (`TBD_` 16 — як `qJournal` ЛР4). Деталі — H03 |
| Вимога | FR-08: журнал після вимкнення живлення; FR-12: без втрат при 100 подіях |

### 4.5. `Camera` (DVP, буфер кадру 38 400 Б, OV7670) — K05

Власник буфера кадру й DVP-пінів: усі стендові команди `CAM …` приходять до неї подіями від `Console`, а не
виконуються в `cmd`, як у ЛР4. SCCB — через `I2cBus`, запис кадру — через `Flash` (спершу заглушка, після H03 —
справжній `Flash`).

## 5. Події

### 5.1. Машина станів `Lock` (ескіз для K03, фінал — `docs/statecharts/lock.puml`, K07)

```
unlocked                     entry: серво UNLOCK, LOG UNLOCKED
  LOCK_REQ                 → locking (LOG LOCK_ACTIVATED)
locking                      LOCK_REQ: ігнорується (E-01: повторні B1 не перезапускають відлік)
  exit_delay                 entry: armX(EXIT_TIMEOUT, 15 с); exit: disarm
    EXIT_TIMEOUT [двері зачинені] → locked
    EXIT_TIMEOUT [відчинені]      → waiting_door (засувка UNLOCK, відлік не перезапускається, FR-13)
  waiting_door
    DOOR_CLOSED (стабільно, з Security) → locked (без нового 15 с)
locked                       entry: серво LOCK, LOG LOCKED
  CODE_OK                  → unlocked (LOG ACCESS_GRANTED) — один раз у суперстані для armed і alarm
  CODE_WRONG               / LOG WRONG_CODE
  DOOR_OPEN                / LOG FORCED_OPEN (без переходу в unlocked, FR-13)
  armed
    MOTION | TAMPER        / LOG (replyTo) → alarm
  alarm                      LOG_ID{id} → CAPTURE_REQ{id}, armX(CAM_TIMEOUT 10 с)
    LOG_ID{NONE}           → armed (журнал повний: кадр не знімається — нема з чим зв'язати; лічильник у DIAG fsm)
    CAPTURE_DONE           / LOG PHOTO | PHOTO_ERR → armed
    CAM_TIMEOUT            / LOG PHOTO_ERR timeout → armed
    MOTION | TAMPER        / LOG (кадр уже йде, нового запиту не шле)
```

Стан дверей: `Lock` тримає приватну копію з останнього `DOOR_OPEN` / `DOOR_CLOSED` (умова переходу), а не читає вхід.
`CAPTURE_DONE` у `unlocked` / `armed` — явно ігнорується (запізнілий кадр, сценарій 9.3.6). Чи знімати кадр на тривогу
поза `LOCKED` — як у ЛР3–ЛР4 (не знімає), K03 звіряє з `sl_fsm.c`.

### 5.2. Таблиця подій

Імена — як у `enum Signals` (`firmware/App/ao.h`), без `_SIG`; типи подій — `ao_events.h`, `ao_lock.h`. Хто кому
надсилає — на діаграмі [`statecharts/interaction.svg`](statecharts/interaction.svg). Динамічна подія береться з пулу:
1 — малі події, 2 — `LineEvt`, 3 — `LogLineEvt`. «Із запасом» — `Q_NEW_X` / `QACTIVE_POST_X`: без місця подію не
надсилають, а рахують; без запасу нестача місця — `Q_onError`.

**Публіковані** (`QACTIVE_PUBLISH`, сигнали `< MAX_PUB_SIG`):

| Сигнал | Хто надсилає | Хто отримує | Параметри | Подія | З ISR? |
|---|---|---|---|---|:-:|
| `CAPTURE_WIN_OPEN` | `Camera` | `Env`, `Storage` | — | статична | ні |
| `CAPTURE_WIN_CLOSE` | `Camera` | `Env`, `Storage`, `Flash` | — | статична | ні |
| `SERVO_MOVED` | `Lock` | `Security` | — | статична | ні |

**Пряме надсилання** (`QACTIVE_POST` та варіанти):

| Сигнал | Хто надсилає | Хто отримує | Параметри | Подія | З ISR? |
|---|---|---|---|---|:-:|
| `BTN_EDGE` | EXTI B1 (PC13) і кнопок 1–4 | `Buttons` | — (фронти — у кільці `key_edges`) | статична, із запасом | так |
| `PIR_EDGE` | EXTI0 (PIR), EXTI9_5 (`MPU_INT`) | `Security` | — (час — у мітках `ev_mark`) | статична, із запасом | так |
| `LINE` | USART2 IDLE, DMA1 Stream5 | `Console` | `LineEvt {kind, text[48]}` | динамічна, пул 2, із запасом | так |
| `TX_SPACE` | USART2 (місце в кільці TX) | `Console` | — | статична, із запасом | так |
| `LOCK_REQ` | `Buttons` | `Lock` | `LockEvt {arg, t_cycles, type}`; `arg` — час B1, мс | динамічна, пул 1, із запасом | ні |
| `CODE_OK`, `CODE_WRONG` | `Buttons` | `Lock` | `LockEvt`; `arg` — кількість символів | динамічна, пул 1, із запасом | ні |
| `MOTION`, `TAMPER`, `DOOR_OPEN`, `DOOR_CLOSED` | `Security` | `Lock` | `LockEvt`; `arg` для `TAMPER` — перевищення порога, мg | динамічна, пул 1, із запасом | ні |
| `BUS_REQ` | `Security`, `Env`, `Camera` | `I2cBus` | `BusReqEvt {replyTo, tag, op, addr7, reg, len, data[8]}` | динамічна, пул 1 | ні |
| `BUS_DONE` | `I2cBus` | `replyTo` запиту | `BusDoneEvt {tag, len, st, data[22]}` | динамічна, пул 1 | ні |
| `FLASH_REQ` | `Storage`, `Camera` | `Flash` | `FlashReqEvt {replyTo, buf, addr, len, tag, op}` | динамічна, пул 1 | ні |
| `FLASH_DONE` | `Flash` | `replyTo` запиту | `FlashDoneEvt {tag, busy, st}` | динамічна, пул 1 | ні |
| `LOG` | `Lock`, `Env` | `Storage` | `LogEvt {replyTo, tag, rec}` | динамічна, пул 1, із запасом | ні |
| `LOG_ID` | `Storage` | `Lock` (`replyTo`, лише `MOTION` / `TAMPER`) | `LogIdEvt {tag, seq}` | динамічна, пул 1 | ні |
| `LOG_CMD` | `Console` | `Storage` | `LogCmdEvt {cmd}`: `d`, `e`, `z`, `LOG ERASE` | динамічна, пул 1, із запасом | ні |
| `LOG_CMD` | `Storage` | собі | `cmd` = продовжити перерваний вивід | статична | ні |
| `LOG_LINE` | `I2cBus`, `Security`, `Flash`, `Storage`, `Console`, `Env`, `Camera` (`AoLog`) | `Console` | `LogLineEvt {len, text[160]}` | динамічна, пул 3, із запасом | ні |
| `CAPTURE_REQ`, `CANCEL` | `Lock` | `Camera` | `CaptureReqEvt {alarm_id}` | динамічна, пул 1, із запасом | ні |
| `CAPTURE_DONE` | `Camera` | `Lock` | `CaptureDoneEvt {event_id, frame_id, status}` | динамічна, пул 1 | ні |
| `CAM_CMD` | `Console` | `Camera` | `LineEvt {kind, text[48]}` | динамічна, пул 2, черга із запасом | ні |
| `CMD_DONE` | `Camera` | `Console` | — | статична | ні |
| `CHUNK` | `Camera` | собі | — | статична | ні |
| `PRINT` | `Console` | собі | — | статична | ні |
| `CTX_PING` | `Console` (`OSCOST CTX`, лише збірка `SL_OS_COST=1`) | `Lock` | — | статична | ні |

**Часові** (`QTimeEvt` у структурі AO; надсилає хук тіку `QTIMEEVT_TICK_FROM_ISR`, тобто з ISR; усі статичні, без
параметрів):

| Сигнал | AO | Інтервал |
|---|---|---|
| `BTN_TIMEOUT` | `Buttons` | до найближчого дедлайну: антидребезг 20 мс або тайм-аут коду 5 с |
| `BUS_RECOVER` | `I2cBus` | у `fault`: перший через 1 тік, далі кожні 10 мс |
| `SEC_TICK` | `Security` | кожні 20 мс |
| `EXIT_TIMEOUT` | `Lock` | 15 с, одноразова |
| `CAM_TIMEOUT` | `Lock` | 10 с; коротша — для повтору запису результату кадру |
| `FLASH_RECOVER` | `Flash` | у `fault`: кожні 100 мс |
| `FLASH_POLL` | `Storage`, `Camera` | 1 мс, одноразова |
| `LOG_POLL` | `Console` | 10 мс, одноразова, заводиться знову після кожного кроку |
| `ENV_TICK` | `Env` | кожні 2 с |
| `ENV_STEP` | `Env` | 20 мс (старт DHT11), 5–26 мс (перетворення BMP180) |
| `ENV_PROBE` | `Env` | у `fault`: кожні 40 мс |
| `LINE_DUE` | `Camera` | до наступної лінії кадру, одноразова |
| `OP_TIMEOUT` | `Camera` | 8 с (кадр, запис), 2 с (SCCB) |
| `CAM_WAIT` | `Camera` | пауза після скидання OV7670, сходження AEC, повтор через 100 мс |

Не надсилаються у звичайній прошивці: `ENV_WARNING` (`Env` пише попередження одразу подією `LOG` у `Storage`, бо
засувкою воно не керує, FR-14; `Lock` обробник має), `QP_SAMPLE_TICK` і `QP_SAMPLE` (лише збірка сценарію 33 B).

### 5.3. Пули подій (`QF_MAX_EPOOL = 3`, реєстрація за зростанням блоку)

| Пул | Блок | Події | Блоків (`TBD_`) | RAM |
|:-:|---:|---|:-:|---:|
| 1 | 20 Б | `KeyEdgeEvt`, `CodeEvt`, `SecEvt`, `CaptureReqEvt`, `LOG_ID`, `FlashDoneEvt`, `CmdEvt` | 32 | 640 Б |
| 2 | 36 Б | `BusReqEvt`, `BusDoneEvt`, `FlashReqEvt`, `LogEvt`, `CaptureDoneEvt` | 24 | 864 Б |
| 3 | 96 Б | `LineEvt`, `LogLineEvt` | 16 | 1 536 Б |

Найбільше одночасно живих подій (сценарій 9.3.5): `LOG_LINE` пачкою під час `STATS` + рядки команд з UART — пул 3;
перевірка `QF_getPoolMin()` після S3 (`QSTAT POOL`, I02). `BUS_REQ` / `FLASH_REQ` — по одному на клієнта (§4).
Розміри — `sizeof` на ARM (вирівнювання 4); K02 додає `Q_ASSERT` на розмір кожного типу ≤ блоку.

## 6. Відхилення від рекомендації RTC ≤ 1 мс

| Де | Тривалість | Чому не ділиться | Що робимо |
|---|---|---|---|
| `Camera`: читання лінії кадру | **1,707 мс** під `PRIMASK` (`rtos-design.md` §4.1, PCLK 187,5 кГц × 320 Б) | лінію не можна перервати посередині: DVP читається програмно за PCLK | 1 лінія = 1 крок; найдовший крок — `line_max_cyc` (DWT) у `Camera_AoStats`, пояснення у звіті (картка K05) |
| `Camera`: перша і друга лінії кадру | до спаду VSYNC → HREF першої лінії (≈ 17 ліній VGA ≈ 35 мс) і ≈ 6,7 мс до другої — очікування HREF у кроці | крок ліній ще не виміряно: без оцінки не можна поставити `LINE_DUE`, а пізній прихід губить лінію (`late_lines`) | з третьої лінії — `LINE_DUE`; як у ЛР4 (там задача так само чекала HREF на піднятому пріоритеті) |
| `Camera`: пошук VSYNC | ≤ `TBD_CAMERA_SEARCH_SLICE_US` 0,5 мс на крок, до ≈ 1 с разом | імпульс VSYNC ≈ 6 мс: опитування рідше за 1 мс (тік 10 мс у сценарії ОС 6) його пропускало б | порція опитування + `CHUNK` собі: між порціями працює кожен готовий AO |
| `Env`: DHT11 | ≈ 24–25 мс, з них 4–5 мс `__disable_irq` (лог 13 ЛР3) | протокол DHT11 бітовий за часом, без апаратного захоплення | H05: поділ на старт (18 мс низького рівня — часовою подією) і читання 40 біт (≈ 5 мс) — або пояснене відхилення |
| `I2cBus`: зависла шина | ≈ 26 мс на виклик (тайм-аут HAL) | вирішує HAL | 3 збої → `fault`, далі запити не чіпають шину |
| `Console`: `STATS` | ≈ 0,12 с друку | — | порціями (§4.3) |
| `Console`: перший крок команди ЛР3–ЛР4 (K06) | весь `Cmd_Execute()` у буфер, без UART; час — вимір на стенді (S1, `TRACE`) | щоб не переписувати команди ЛР3–ЛР4 на кроки і зберегти формат рядків для порівняння | друк — по рядку за крок (§4.3); як дотриматись рекомендації — §6.2 |

### 6.1. Вікно зйомки (наступник K04 ЛР4)

Між масками ліній ≈ 6,65 мс (крок лінії 8,36 мс). Щоб не запізнитися до HREF наступної лінії (у ЛР4 до виправлення
`b153f2c` — 9–10 коротких ліній на кадр):

1. Після знайденого VSYNC `Camera` викликає `CaptureGate_Begin()`: прапорець вікна, далі `App_CaptureBegin()` (`app_rtos.c`)
   піднімає пріоритет **задачі FreeRTOS** `Camera` до 10 (`vTaskPrioritySet`; пріоритет QP — `me->prio`, індекс AO — не
   змінюється) і викликає `BSP_CaptureWindow(true)` (`bsp.c`) — публікація `CAPTURE_WIN_OPEN`. Після останньої лінії
   (або `CANCEL` / тайм-ауту посеред кадру) — `CaptureGate_End()`: тіки, базовий пріоритет, `CAPTURE_WIN_CLOSE`.
2. Між лініями `Camera` ставить `LINE_DUE` на n тіків, n × тік ≤ (крок до наступної лінії − `TBD_CAPTURE_WAKE_MARGIN_US`
   1 мс), як у ЛР4, і виходить із кроку — нижчі AO працюють ≈ 4–5 мс з кожних 8,36 мс; на `LINE_DUE` камера витісняє
   будь-кого й чекає HREF.
3. `Env` у вікні не починає DHT11 (відкладає `TICK` до `CAPTURE_WIN_CLOSE`) — замість перевірки прапорця
   `Platform_CameraWindowActive()` у ЛР4.
4. Догін тіків ОС і HAL по кожній лінії лишається — це BSP: `CaptureGate_LineDone()` → `App_CaptureLineDone()` (без сну,
   на відміну від `App_CaptureLineGap` ЛР4), `CaptureGate_LostTicks`.

**Це виняток з п. 4.1** (виклик FreeRTOS в обробці AO через функцію BSP). Альтернатива без винятку — дати `Camera`
пріоритет 10 постійно (кроки поза вікном короткі: SCCB-запити й `FLASH_REQ` подіями), але це суперечить картці K05
(«найнижчий пріоритет») і методичці §7.1. Рішення — на розборі; перевірка на стенді: `late_lines = 0` і `short = 0` на
20 зйомках із TAMPER під час зйомки (E-02), як у ЛР4.

### 6.2. Перший крок команд ЛР3–ЛР4 у `Console`: як дотриматись рекомендації 1 мс

Рекомендація (методичка, розд. 3, «Рекомендовано»): RTC-крок не довший за 1 мс, довшу роботу ділять на частини.
Зараз (K06) перший крок `STATS`, `MEM`, `TASKS`, `QSTAT` виконує весь `Cmd_Execute()` у буфер. Час кроку ще не виміряно
(`TRACE` або `ev_mark` навколо кроку в S1). Оцінка без виміру: `STATS` — десятки рядків `vsnprintf` у RAM, без UART,
тобто одиниці мілісекунд.

Чим це загрожує. `Console` має пріоритет 3, тож довгий крок затримує лише її власні події і нижчі AO: `Env` (2) і
`Camera` (1) поза вікном зйомки. `Lock`, `Security`, `Buttons`, `I2cBus`, `Flash`, `Storage` витісняють `Console` у
будь-якій точці кроку. Під час вікна зйомки `Camera` піднята до 10 (§6.1) і теж не чекає.

Як дотриматись, якщо вимір покаже > 1 мс:

1. **Секції за кроками.** `STATS` уже складається з незалежних блоків: заголовок, таблиця `sched` (`STAT`, `JITTER`),
   `perf`, рядки `DIAG` по модулях, `STATS_END`. Кожен блок — окремий крок з перехопленням у той самий буфер.
   Крок стає не довшим за найбільший блок. Зміни — лише в `console_bridge.c` і розбиття `Stats_Print()` на виклики
   блоків, формат рядків не змінюється.
2. **Рядок за крок.** Кожна функція друку стає генератором «дай рядок n», як `Cmd_HelpLine()`. Найкоротший крок, але
   правки в `stats.c`, `sl_diag.c`, `os_metrics.c`, `qp_metrics.c` (різні власники) і ризик змінити формат —
   потрібні хостові тести «старий вивід = новий вивід» на тих самих лічильниках.
3. **Узгодженість знімка.** Друк кроками читає лічильники в різні моменти, тож рядки одного `STATS` можуть
   розійтися (наприклад, сума за задачами ≠ загальному часу). Для варіантів 1–2 лічильники треба спершу скопіювати
   одним коротким кроком, а друкувати з копії.

Рішення K06: лишити один крок і виміряти в S1. Якщо крок > 1 мс — варіант 1 (найменше правок, формат незмінний),
у звіті — виміряний час до і після.

## 7. Переривання (методичка §5.9)

| Переривання | NVIC | Що робить ISR | Кому подія |
|---|:-:|---|---|
| EXTI0 (PIR) | 5 | `ev_mark`; `QACTIVE_POST_FROM_ISR(AO_Security, &pirEvt)` | `Security` |
| EXTI1, EXTI4, EXTI9_5 (кнопки 1–4) | 5 | `KeyEdgeEvt` або `KEYn_BURST` | `Buttons` |
| EXTI9_5 (MPU_INT) | 5 | `ev_mark`; `MPU_INT` | `Security` |
| EXTI9_5 (VSYNC, EXTI8) | 5 | лише `vsync_count++` (вимірювальний лічильник) | — |
| EXTI15_10 (B1) | 5 | `ev_mark`; `B1` | `Buttons` |
| DMA1_Stream5, USART2 IDLE | 15 | рядок з DMA-кільця → `LineEvt` | `Console` |
| SysTick → `vApplicationTickHook` | 15 | `QTIMEEVT_TICK_FROM_ISR(0U, &woken, NULL)` + старші 32 біти DWT (ЛР4, рішення 6) + `AppRtos_TickExtra` | часові події |
| TIM11 (тік HAL) | 4 | `HAL_IncTick()` — API ядра й QP не викликає | — |

Шов лишається з ЛР4: `HAL_GPIO_EXTI_Callback` (`platform_io.c`) → слабка `Platform_IrqWake(src)`; сильна версія
переходить з `app_rtos.c` у `bsp.c` і замість `xTaskNotifyFromISR` надсилає події QP. Усе, що потребує
`BaseType_t woken`, — у `bsp.c`.

## 8. Що лишається спільним (виняток п. 4.1.4 — вимірювальні лічильники)

`perf` (`Perf_StatAdd`), таблиця `sched` (статистика `STAT` / `JITTER`), `DIAG name=…`, `ev_mark` / `*_lat`,
`key_lost`, `vsync_count`, `LOST lines= logs=`, найбільша заповненість черг `l_qMax` (§8.4 методички) — пишуть AO та ISR,
читає `Console`. Доступ — як у ЛР4 (`App_CriticalEnter` = `QF_CRIT_ENTRY` / `taskENTER_CRITICAL`), лише на копіювання.
Кількість цих місць іде у фінальну таблицю окремим рядком від «спільних змінних логіки» (там має бути 0).

### 8.1. Об'єкти ядра поза AO після K06

Прикладних задач ЛР4 немає (`app_rtos.c` лише запускає `OsScenario_Start()`), таймерів FreeRTOS у прошивці немає
(`configUSE_TIMERS` = 0), м'ютекса журналу `mLog` немає (`App_LogLock()` — слабка порожня). Перевірка методички §4.4
(`grep` по `App/` без `bsp.c` і `main.c`) нічого не знаходить. Що лишилось і чому:

| Об'єкт | Де | Хто бере | Чому лишається |
|---|---|---|---|
| задачі AO (9) | `bsp.c`, `QActive_start()` | — | сама модель ЛР5 |
| м'ютекс `mI2c` | `platform_os.c` | лише `I2cBus` (`bus_bridge.c`) | драйверний рівень ЛР3–ЛР4 без змін; один власник — очікування немає, лічильник `lock_timeouts` = 0 |
| м'ютекс `mSpi` | `platform_os.c` | лише `Flash` (`storage_bridge.c`) | те саме; сценарій ОС 1B робить його двійковим семафором |
| м'ютекс `mUartTx`, семафор TX | `uart_os.c` | лише `Console` (власник UART) і `FATAL` | `printf` ЛР3–ЛР4 іде через власника; перехоплення K06 — без м'ютекса |
| черги поштових скриньок | `bus_bridge.c`, `storage_bridge.c` | синхронні виклики ЛР3–ЛР4 до `I2cBus` / `Flash` | H02 / H03 (Колодницький) |
| `Tmr Svc`, `tmrBusy`, задачі сценаріїв | `os_scenario.c` | лише з `OS_SCENARIO` | сценарії ОС H05 / H06 |

Прибрано в K06: задача `cmd` і передача рядка з `Console` (`ConsoleBridge_CmdPassDone`), Super Loop ЛР3
(`App_Loop`, `Sched_RunOnce`, `App_SensorService` — нагляд за MPU-6050 тепер стан `servicing` у `Security`),
блокувальна зйомка `CAM TEST` (`CamTest_Capture`, `Platform_CameraCapture`, `App_CaptureLineGap`), `camera.c`,
`sl_camera_frames.c`, список запитів `sl_camera_link.c`, FSM `sl_fsm.c` (лишились назви станів), клавіші стенда ЛР2
(`bench.c`) і стендові команди кадрів у Flash. Клавіші журналу `d`, `e`, `z`, `LOG ERASE` лишились — їх виконує `Storage`.

Задачі поза AO немає і у вимірювальних збірках. `OSCOST CTX` (`SL_OS_COST=1`) у ЛР4 будив окрему задачу `ctxhi`
(пріоритет 6); у ЛР5 `Console` (3) шле статичну `CTX_PING` в `Lock` (6) — той самий перепад пріоритетів, без нової
задачі (методичка, розд. 3: «інших прикладних задач, крім задач AO, немає»). Формат рядка
`OSCOST name=ctx_switch …` той самий, але число тепер містить доставку події QP (черга FreeRTOS у порту) і
диспетчеризацію `Lock`, а не лише перемикання контексту: для звіту це вартість «подія → крок AO» проти
«сповіщення → задача» в ЛР4.

## 9. Діаграма взаємодії

```mermaid
flowchart LR
  subgraph ISR["Переривання (NVIC 5 / 15)"]
    EXB1["EXTI15_10 B1"]
    EXK["EXTI1/4/9_5 кнопки 1–4"]
    EXPIR["EXTI0 PIR"]
    EXMPU["EXTI9_5 MPU_INT"]
    UART["DMA1_S5 + USART2 IDLE"]
  end
  TICK(["SysTick → vApplicationTickHook<br/>QTIMEEVT_TICK_FROM_ISR"])

  BTN["Buttons (9)"]
  BUS["I2cBus (8)<br/>власник I²C1"]
  SEC["Security (7)"]
  LCK["Lock (6)<br/>ієрархічна МС"]
  FLS["Flash (5)<br/>власник SPI2 / W25Q64"]
  STO["Storage (4)<br/>власник журналу"]
  CON["Console (3)<br/>власник UART TX"]
  ENV["Env (2)"]
  CAM["Camera (1)<br/>власник DVP і буфера кадру"]

  EXB1 -- B1 --> BTN
  EXK -- "KEY_EDGE / KEYn_BURST" --> BTN
  EXPIR -- PIR --> SEC
  EXMPU -- MPU_INT --> SEC
  UART -- LINE --> CON

  TICK -. "TIMEOUT (антидребезг 20 мс / код 5 с)" .-> BTN
  TICK -. "RECOVER 10 мс" .-> BUS
  TICK -. "TICK 20 мс" .-> SEC
  TICK -. "EXIT_TIMEOUT 15 с, CAM_TIMEOUT 10 с" .-> LCK
  TICK -. "POLL 1 мс" .-> STO
  TICK -. "TX_POLL" .-> CON
  TICK -. "TICK 2 с, CONV" .-> ENV
  TICK -. "LINE_DUE, OP_TIMEOUT, POLL" .-> CAM

  BTN -- "LOCK_REQ, CODE_OK, CODE_WRONG" --> LCK
  SEC -- "MOTION, TAMPER, DOOR_OPEN, DOOR_CLOSED" --> LCK

  SEC -- BUS_REQ --> BUS
  ENV -- BUS_REQ --> BUS
  CAM -- "BUS_REQ (SCCB)" --> BUS
  CON -- "BUS_REQ (CAM REG)" --> BUS
  BUS -- BUS_DONE --> SEC
  BUS -- BUS_DONE --> ENV
  BUS -- BUS_DONE --> CAM
  BUS -- BUS_DONE --> CON

  LCK -- "LOG (replyTo)" --> STO
  SEC -- "LOG (DOOR_*)" --> STO
  ENV -- "LOG (ENV_WARNING)" --> STO
  CAM -- "LOG (PHOTO / PHOTO_ERR)" --> STO
  CON -- LOG_CMD --> STO
  STO -- LOG_ID --> LCK

  STO -- FLASH_REQ --> FLS
  CAM -- "FLASH_REQ (кадр)" --> FLS
  FLS -- FLASH_DONE --> STO
  FLS -- FLASH_DONE --> CAM

  LCK -- "CAPTURE_REQ, CANCEL" --> CAM
  CAM -- CAPTURE_DONE --> LCK
  CON -- CAM_CMD --> CAM
  CAM -- CHUNK --> CAM
  CAM -. "publish CAPTURE_WIN_OPEN / CLOSE" .-> ENV

  BTN -- LOG_LINE --> CON
  BUS -- LOG_LINE --> CON
  SEC -- LOG_LINE --> CON
  LCK -- LOG_LINE --> CON
  FLS -- LOG_LINE --> CON
  STO -- LOG_LINE --> CON
  ENV -- LOG_LINE --> CON
  CAM -- LOG_LINE --> CON

  classDef owner fill:#fde2e1,stroke:#c0392b,stroke-width:2px,color:#000
  class BUS,FLS,STO,CON,CAM owner
```

Суцільні стрілки — пряме надсилання (`QACTIVE_POST`), пунктир — публікація через QF і часові події (`QTimeEvt`, хук
тіку). Червоним — AO-власники ресурсів (§4; власник ШІМ серво — `Lock`, ресурс без клієнтів, тому не виділено).
`Flash` власних часових подій не має: очікування готовності — у клієнтів (§4.2). `LOG_LINE` — від усіх AO, `Console`
друкує їх і власні відповіді.

## 10. Пам'ять (оцінка до виміру, методичка §8.4)

| Складова | Оцінка |
|---|---:|
| Стеки AO (§2) | 10 880 Б |
| Черги AO: (16 + 8 + 8 + 8 + 8 + 16 + 16 + 4 + 8) × 4 Б | 368 Б |
| Черга відкладених `Storage` 16 (+ `Console` 8, якщо H04 обере defer) × 4 Б | 64–96 Б |
| Пули (§5.3) | 3 040 Б |
| Таблиця підписників, структури AO (`StaticTask_t` + `StaticQueue_t` + поля) | з map-файла (K02 / K06) |
| Знято з ЛР4: `Tmr Svc` (256 слів + черга таймерів), стек `IDLE` без змін | −1 024 Б і більше |

## 11. Прийняті рішення

| № | Питання | Рішення | Хто погодив |
|---|---|---|---|
| 1 | `Console` нижче за клієнтів UART | так (§2.1): клієнти не чекають відповіді, тож інверсії немає | Сюкало, Колодницький (H04) |
| 2 | Вікно зйомки: підняття пріоритету в `bsp.c` (виняток) чи `Camera` постійно 10 | підняття на вікно (§6.1), як перевірено на стенді в ЛР4; виняток з п. 4.1 описується у звіті. Перевірка на стенді — Собкович (M02) | Сюкало |
| 3 | `seq` журналу лише в `Storage`; `seq` і `LOG_ID` — одразу в будь-якому стані, у `deferQ` лише запис у Flash; `LOG_ID{NONE}` — кадр не знімається | так (§4.4, §5.1); реалізовано в H03 | Колодницький (H03) |
| 4 | Сторінка Flash — вказівник з передачею володіння, а не копія в події | так (§4.2); реалізовано в H03 (`docs/qp-owners.md`) | Колодницький (H03) |
| 5 | `vTaskSuspendAll` навколо кадру SPI | лишається, як у ЛР4 (I06: тайм-аут HAL на витісненому кадрі): кадр CS↓…CS↑ іде з призупиненим планувальником (`platform_os_preempt_off` у `platform_bus.c`). У вікні зйомки `Flash` запитів не виконує, а відкладає до `CAPTURE_WIN_CLOSE` (H03) | Колодницький |
| 6 | Розміри черг, пулів, стеків (`TBD_`) | стартові — з цього документа, остаточні — за `QSTAT` / `STACK` після S3 | Непорожній (I02), Собкович |
| 7 | Вікно зйомки: хто про нього знає | `Env` (відкладає DHT11) і `Storage` — підписані на `CAPTURE_WIN_OPEN` / `CLOSE`. `Flash` початок вікна визначає за прапорцем `App_CaptureActive()`, який камера ставить одразу після VSYNC, а на подію підписана лише `CAPTURE_WIN_CLOSE`. **Виняток з п. 4.1.4** (спільна змінна замість події): `CAPTURE_WIN_OPEN` стоїть у черзі `Flash` за іншими запитами й доходить, коли лінії вже читаються, — на стенді це давало `short_frame` (H03). Прапорець рахується в рядку «спільні змінні» фінальної таблиці й описується у звіті. `I2cBus` у вікні поки не зупиняється — відкрите питання, `short_frame` ≈ 20 % на main (issue #117) | Коваль (K05), Колодницький (H03, #117) |
| 8 | Програмні таймери FreeRTOS (`configUSE_TIMERS`) | K06: 0 у прошивці ЛР5, 1 лише зі сценаріями ОС (`OS_SCENARIO`: `tmrBusy`). До K06 лишались (1) для `tmrExitDelay` / `tmrKeyDeb` | Коваль (K02, K06), Колодницький (H06) |
| 9 | Host-тести AO | QEP + QF на хості без FreeRTOS: хостовий порт `tests/qp_host` (K02; один потік, цикл подій і тік керує тест), а не `ports/posix-qv` | Коваль (K02), Колодницький (H01) |
| 10 | Клавіші стенда ЛР2 і мертвий код ЛР3–ЛР4 (K06) | прибрано з прошивки ЛР5 (§8.1); у тегах `lab3`, `lab4` лишаються | Коваль (K06) |
| 11 | Команди ЛР3–ЛР4 у `Console` (K06) | виконує `Cmd_Execute()` з перехопленням `printf` (§4.3, §6) | Коваль (K06) |

## 12. Розбір схеми з командою (15 хв)

1. Таблиця AO і пріоритети (§2, §2.1) — 4 хв; рішення 1 і 2 з §11.
2. AO-власники і протокол запит / відповідь (§4) — 5 хв; рішення 3–5 (Колодницький).
3. Події, пули, переривання (§5, §7) — 3 хв; I02: що міряє `QSTAT`.
4. Хто з чим стартує після K02 (K03–K05, H02–H05) — 3 хв.
