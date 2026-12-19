# AO-власники ресурсів ЛР5: I2cBus, Flash, Storage, Console, Env

Пропозиція до спільної схеми `docs/qp-design.md`: що ці AO дають іншим і чого чекають від
підключення QP/C. Пріоритети й нумерація сигналів тут — чернетка, остаточні — у схемі.

**Стан:** I2cBus, Flash, Storage, Console і Env працюють у прошивці (`Core/Src/bsp.c`). Тести на ПК — `tests/unit/ao`
(порт `tests/qp_host`). Список увімкнених AO — `AO_SOURCES` у `firmware.mk`. Перевірено на платі
(`745c88a`): прогони — `docs/lab_5/bench-runs.md`.

## 1. Хто чим володіє

| AO | Ресурс | Замість ЛР4 | Клієнти | Вхідні події |
|---|---|---|---|---|
| I2cBus | I2C1 | `mI2c` | Security (MPU-6050), Env (BMP180), Camera (SCCB) | `BUS_REQ` |
| Flash | SPI2, W25Q64 | `mSpi` | Storage, Camera | `FLASH_REQ` |
| Storage | журнал | `mLog`, задача storage | Lock, Camera, Env | `LOG`, `LOG_CMD` |
| Console | USART2 | `mUartTx`, задачі cmd і logger | усі | `LOG_LINE`, `LINE`, `TX_SPACE` |
| Env | DHT11 (PB6) | задача env | — | `BUS_DONE`, `CAPTURE_WIN_OPEN` / `CLOSE`, часові |

Діаграми станів — `docs/statecharts/`. Збіг діаграм з кодом перевіряє
`python3 scripts/check_statecharts.py` (стани, переходи = `Q_TRAN(`, сигнали).

## 2. Протокол запит / відповідь

- Запит несе `replyTo` і `tag`. Власник відповідає рівно однією подією з тим самим `tag`,
  у стані `fault` теж — одразу й з помилкою.
- Клієнт тримає не більше одного запиту до одного власника. Тоді черга власника завдовжки
  «клієнти + часова подія» не переповнюється.
- Буфер у `FLASH_REQ` передається вказівником: від запиту до `FLASH_DONE` клієнт його не чіпає.
- `FLASH_DONE` з `busy = true` означає «мікросхема ще пише або стирає, запит не виконано»:
  клієнт повторює його зі стану опитування. Готова частина — `flash_client.h`.
- `LOG` у будь-якому стані Storage одразу отримує номер і `LOG_ID` — до запису у Flash. Результат запису — у рядку
  `EVT …,flash=ok|err`. Немає місця у черзі відкладених — `LOG_ID` з `SL_LOG_ID_NONE`, номер не витрачається.
- `Storage_post()` повертає `false`, якщо немає місця в пулі або черзі AO; `LOG_ID` тоді не буде.
- Вікно зйомки: обмін SPI на час кадру CS↓…CS↑ зупиняє перемикання задач, і камера пропускала лінії
  (`short_frame`). Тому **Flash сама** не чіпає SPI, поки камера читає лінії: прапорець `App_CaptureActive()`
  (`capture_gate.h`, камера піднімає його синхронно після VSYNC) перевіряється під призупиненим планувальником,
  запит будь-якого клієнта (Storage, міст задач ЛР4) відкладається і виконується після `CAPTURE_WIN_CLOSE`.
  Перевірки лише в клієнті не досить: подія `CAPTURE_WIN_OPEN` стоїть у його черзі за іншими, а вже надісланий
  запит чи запит через міст її не бачать. Storage додатково не надсилає запитів і опитувань BUSY у вікні
  (`FlashClient_hold`), щоб не ганяти події. `DIAG name=flash`: `capture_held=` — відкладено у Flash,
  `storage_held=` — не надіслано Storage.

Для камери готовий автомат `frame_io.h`: збереження кадру і `CAM LOAD` по одній сторінці за крок.
Приклад AO з двома станами — `tests/unit/ao/test_ao_flash.c`.

## 3. Пріоритети (вимоги, не числа)

1. I2cBus і Flash — вище за всіх своїх клієнтів (методичка §5.8).
2. Storage — вище за Camera: після кожного стирання обидва повторюють запит на тому самому
   тіку, і журнал має пройти першим.
3. Console — нижче за решту AO: вивід нікого не затримує.

## 4. Черги й пули

| Що | Розмір | Чому |
|---|---|---|
| черга I2cBus | клієнти + 2 | запити по одному від клієнта, `BUS_RECOVER` |
| черга Flash | клієнти + 2 | те саме, `FLASH_RECOVER` |
| черга Storage | 16 | 6 місць завжди вільні для службових (`FLASH_DONE`, `FLASH_POLL`, `LOG_CMD`, recall, `CAPTURE_WIN_OPEN` / `CLOSE`), решта — `LOG`; пачка журналу чекає в черзі відкладених (16) |
| черга Console | ≥ 32 | рядки `LOG_LINE` + `LINE` + 5 службових |
| черга Env | 8 | відповідь шини і три часові події |
| пул малих подій | TBD_ | до 16 відкладених `LOG` + запити й відповіді |
| пул `LogLineEvt` | TBD_ | кожен блок ≈ 170 Б; тести проходять з 16 |
| стеки | TBD_ | виміряти на платі; найбільший кадр функції AO — 96 Б (`-fstack-usage`), без `snprintf` |

«Службові» місця потрібні, бо `QActive_recall()` і часові події при повній черзі викликають `Q_onError`.

### Переповнення (методичка §9.3, сценарій 4)

| Сигнал | Поведінка | Чому |
|---|---|---|
| `BUS_REQ`, `FLASH_REQ`, `*_DONE` | `Q_onError` | можливе лише при помилці проєктування черг |
| `LOG` | відмова з лічильником `dropped` | як повна FIFO у ЛР4; замок не перезапускається |
| `LINE` (ISR) | не губиться: рядок чекає в ISR, решта байтів — у DMA-кільці 4 КБ; переповнилось кільце — `ERR,cmd=dropped` і лічильник | потік з ПК не має перезапускати замок, а команди — губитись |
| `LOG_LINE` | `AoLog()` повертає `false` | Storage повторює, решта рахує |
| `TX_SPACE` (ISR) | втрата | страхує `LOG_POLL` кожні 10 мс |

## 5. Що підключити після появи QP/C у прошивці

1. `firmware.mk`: додати `App/ao/*.c` до `OWN_SOURCES` і `-IApp/ao` до `C_INCLUDES`.
2. До `QF_run()`, після `App_Init()` (він монтує журнал блокувально, ядро ще не працює):

   ```c
   static const i2cbus_port_t bus = { Platform_BusWrite, Platform_BusReadReg,
                                      Platform_BusSccbRead, Platform_BusRecover };
   static const console_port_t con = { Platform_UartTxFree, Platform_UartTxWrite, Perf_TimeUs64 };
   static const env_port_t env = { Platform_Dht11Start, Platform_Dht11Read };

   I2cBus_ctor(&bus);
   Flash_ctor(&flash_dev);   /* копія app_devices.flash з шиною Platform_FlashSpiOwner() */
   Storage_AoCtor(Storage_Journal(), Storage_Ready(), SmartLock_JournalLastSeq() + 1U);
   Console_ctor(&con, commands, n_commands);
   Env_ctor(&env, (app_devices.baro_status == DEV_OK) ? &app_devices.baro : NULL);
   ```
3. Переривання: DMA1 Stream5 (HT, TC) і USART2 IDLE → `Console_rxFromISR(Platform_UartGetChar, &woken)`;
   USART2 TXE, коли `UartTx_Irq()` повернула `true`, → `Console_txSpaceFromISR(&woken)`.
   Їхній пріоритет — не вище за `configMAX_SYSCALL_INTERRUPT_PRIORITY`.
4. `ENV_WARNING` Env шле одразу записом журналу (`LOG`) у Storage, без Lock.
5. Команди інших модулів (`STATS`, `MEM`, `VER`, `HELP`, `TASKS`, `CAM …`, `QSTAT`) — функціями
   «один рядок за виклик» (`console_step_t`) у таблиці `commands`. Вбудовані: `PING`, `d`, `e`, `z`, `LOG ERASE`.
6. Прибрати задачі env, storage, cmd, logger, м'ютекси `mI2c`, `mSpi`, `mLog`, `mUartTx` і підміну `printf`.
7. Тік 200 Гц: інтервали `MS()` самі йдуть за `configTICK_RATE_HZ`.

### Перехідний період: задачі ЛР4 і I2cBus

Власник шини один, тому задачі ЛР4 теж ходять через нього:

- `Platform_SensorI2c()`, `Platform_Sccb*()`, `Platform_I2cProbe()` після старту ядра викликають
  `Platform_BusOwnerXfer()` (`Core/Src/bus_bridge.c`): `BUS_REQ` → сон до `BUS_DONE`. Між собою задачі чергуються на
  `mI2c`; сам обмін виконує лише I2cBus. До старту ядра (self-test) працює старий шлях через HAL.
- USART2 (`Core/Src/console_bridge.c`): переривання DMA, IDLE і TXE — до Console; `printf` задач ЛР4 збирає рядок під `mUartTx` і
  шле його як `LOG_LINE`. Задачі `logger` немає: EVT, LOAD, STACK / HEAP і рядки кадру друкує Console за `LOG_POLL`.
- Console сама виконує `PING`, `MARK`, `HELP`, `d`, `e`, `z`, `LOG ERASE`. Решту (`STATS`, `MEM`, `TASKS`, `VER`, `CAM …`, клавіші стенда)
  доручає задачі `cmd`, по одній, і чекає `CMD_DONE`, тож порядок і формат відповідей — як у ЛР4. `cmd` зникає в K06.
- DHT11 і BMP180 веде AO Env, задачі `env` немає. Нагляд за MPU-6050 (`MPU,FAULT`, `MPU,RECOVER`) до K04 робить задача `cmd`.
- Вікно зйомки: `CAPTURE_WIN_OPEN` / `CLOSE` публікує `BSP_CaptureWindow()` із задачі, що знімає; у K05 — сама AO Camera.
- `QSTAT` (I02): функція `console_step_t` у таблиці `Console_ctor()`, `console_bridge.c`.
- W25Q64: `app_devices.flash` після старту ядра виконує обміни через `exec` (`Core/Src/storage_bridge.c`): один `FLASH_REQ` —
  одна відповідь, готовність чекає задача-клієнт. `mSpi` тримається лише на один обмін, а не на все стирання.
- Журнал: `SmartLock_LogEvent()` шле `LOG` і чекає `LOG_ID`; команди `d`, `e`, `z`, `LOG ERASE` — `LOG_CMD`. Задачі `storage` більше
  немає, FIFO `sl_journal.c` працює лише до старту ядра. Викликати з критичної секції не можна.
- Команда `p`: подія тестового кадру друкується рядком `EVT …,name=TEST`, а не `LOG,seq=…`.
- Час очікування шини в клієнті (`BUS_REQ` → `BUS_DONE`) і лічильники — рядки `DIAG name=i2cbus` і `DIAG name=flash` у `STATS`.
- Місток зникає в K06, коли Security і Camera стануть AO.
- Відмінність від ЛР4: після збою шина відновлюється не одразу, а у `fault` — після трьох збоїв поспіль.

## 6. Перемикачі для сценаріїв §9.3

| Сценарій | Прапорець збірки |
|---|---|
| 2: блокувальне очікування у Storage | `-DQP_SCN_STORAGE_BLOCK=1` |
| 2: I2cBus чекає 5 мс в обробнику | `-DQP_SCN_BUS_WAIT_MS=5U` |
| 4: `LINE` через `QACTIVE_POST_FROM_ISR` | `-DQP_SCN_LINE_ASSERT=1` |

Решта сценаріїв і команда `make qp-scenarios` потребують зібраної прошивки.

## 7. Відхилення від рекомендованого кроку ≤ 1 мс

| Де | Скільки | Чому |
|---|---|---|
| I2cBus, читання MPU-6050 | ≈ 1,6 мс (виміряно в ЛР4) | 14 байтів на 100 кГц, опитування HAL |
| I2cBus, обірваний обмін | до 10 мс (`BOARD_I2C_TIMEOUT_MS`) | тайм-аут HAL; після трьох поспіль — `fault` |
| Env, обмін з DHT11 | ≈ 5 мс (виміряно в ЛР4) | протокол не можна перервати; старт 20 мс винесено в часову подію |

Відновлення датчика до 100 мс виконується для BMP180. DHT11 можна читати не частіше 1 разу на
секунду (datasheet), тож він повертається з наступним періодом 2 с.
