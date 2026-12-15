# Специфікація метрик, форматів логів та шаблонів результатів (SmartLock — ЛР3, ЛР4, ЛР5)

## 1. Апаратна та системна база вимірювань

* **Мікроконтролер:** STM32F411RET6 (NUCLEO-F411RE)
* **Тактування:** `SYSCLK = 96 МГц` (HSE 8 МГц bypass), `APB1 = 48 МГц`, `APB2 = 96 МГц`
* **Ресурси пам'яті:** `FLASH = 512 КБ`, `RAM = 128 КБ`
* **Дискретність лічильника циклів `DWT->CYCCNT`:** 1 такт = $\approx 10.42\text{ нс}$ (період переповнення 32-бітного лічильника при 96 МГц становить $\approx 44.74\text{ с}$)
* **Інтерфейс виводу діагностики:** `USART2` (`PA2/PA3`, `115200 8N1`) через ST-LINK VCP / YP-05
* **Комбіновані методи вимірювання:**
  1. Програмні лічильники тактів ядра (`DWT`) для внутрішніх часових інтервалів.
  2. Подієві логи з мітками часу мікроконтролера (`EVT`) для довгих ланцюжків операцій.
  3. Службові піни `GPIO` + логічний аналізатор (PulseView) для зовнішньої апаратної верифікації.
  4. Звіти компілятора/лінкера (`--print-memory-usage`, `.map`, `.su`) та *stack painting* (`0xDEADBEEF`) для контролю пам'яті.

---

## 2. Перелік вимірюваних метрик

| Код метрики | Назва метрики | Одиниці / Формат | Що саме вимірюється в SmartLock | Спосіб виміру |
| :--- | :--- | :--- | :--- | :--- |
| **M-01** | Час виконання задачі ($T_{\text{task}}$) | `min / avg / max` (мкс) | Тривалість runtime-задач Super Loop за `docs/tasks.md`: `fsm`, `buttons`, `security` (MPU-6050, PIR, геркон), `env` (DHT11, BMP180), `camera` (OV7670), `storage` (W25Q64), `uart`. У поточному каркасі `camera` ще не зареєстрована у `app_tasks.c`, тому її статистика з’явиться після інтеграції | `DWT` + службові GPIO |
| **M-02** | Період головного циклу ($T_{\text{loop}}$) | `min / avg / max` (мкс) | Повний час однієї ітерації `while(1)` у холостому та навантаженому режимах | `DWT` |
| **M-03** | Затримка реакції на подію ($L_{\text{event}}$) | `min / avg / max / p99` (мкс) | Час від виникнення події до початку реакції в циклі: кнопка блокування (`PC13`), кодові кнопки (`PA1/4/7/9`), `PIR` (`PA0`), геркон (`PB4`), прийом команди UART | `DWT` (мітка ISR або polling $\rightarrow$ обробка) + логічний аналізатор |
| **M-04** | Джитер періодичних задач ($J_{\text{task}}$) | `min / max` відхилення (мкс), гістограма | Відхилення реального інтервалу запуску періодичних задач (`buttons`, `security`, `env`) від заданого періоду $T_{\text{nom}}$ та кількість пропущених запусків (`dt > 2 * T_nom` у `sched.c`) | `DWT` |
| **M-05** | Завантаження CPU ($U_{\text{CPU}}$) | `%` (вікно 1000 мс; у `sched.c` статистика `cpu_load_pm` у проміле, для % ділити на 10) | Частка часу за секунду, коли задачі виконували реальну роботу (без урахування порожніх перевірок таймерів) | `DWT` |
| **M-06** | Статична пам'ять Flash та RAM | Байти та `%` | Загальне заповнення `FLASH` і `RAM`, розбивка за секціями (`.text`, `.data`, `.bss`), модулями (`*.o`) та найбільшими символами | `-Wl,--print-memory-usage`, `arm-none-eabi-size`, `nm` |
| **M-07** | Використання стека (Static & Peak) | Байти / Запас (байт) | Статичний розмір кадрів функцій (`.su`) та фактичний максимум заповнення стека під час сценарію S3 | `-fstack-usage` + *Stack Painting* (`0xDEADBEEF`) |
| **M-08** | Використання динамічної пам'яті (Heap) | `arena / used / free` (байт) | Пікове виділення та перевірка відсутності витоків після тривалої роботи (якщо використовується `malloc`) | `mallinfo()` |

---

## 3. Протокол форматів UART-логів (контракт для парсингу)

Усі діагностичні рядки повинні починатися з фіксованого префікса великими літерами та завершуватися `\r\n`. Час прибуття рядка на ПК **не використовується** через буферизацію USB VCP — усі часові мітки формуються всередині STM32. Формати `STAT`/`EVT`/`JITTER`/`LOAD`/`MEM` нижче — цільовий контракт для реалізації вимірювань і парсера; у поточному каркасі ще не всі ці рядки реалізовані.

### 3.1. Банер версії збірки (на старті системи)
Фіксує точний коміт прошивки для прив'язки логів до бінарного файлу:
```text
BUILD,fw=SmartLock,lab=LR3,git=<short_hash>,cpu_hz=96000000,loop=superloop
```
*Приклад:* `BUILD,fw=SmartLock,lab=LR3,git=a1b2c3d,cpu_hz=96000000,loop=superloop`

У ЛР4: `lab=LR4`, `loop=freertos` — так логи ЛР3 і ЛР4 не переплутати.

### 3.2. Статистика часу виконання задач та затримок (`STAT`)
Виводиться за командою `STATS` або після завершення тестового прогону:
```text
STAT name=<task_or_latency_name> n=<count> min_us=<min> avg_us=<avg> max_us=<max>
```
*Приклади:*
```text
STAT name=loop n=45210 min_us=42 avg_us=68 max_us=98400
STAT name=security n=9000 min_us=210 avg_us=235 max_us=640
STAT name=camera n=15 min_us=33100 avg_us=33450 max_us=34200
STAT name=flash_erase n=5 min_us=45200 avg_us=51000 max_us=68400
STAT name=btn_b1_lat n=40 min_us=18 avg_us=410 max_us=96500
```
*Регулярний вираз для парсингу:* `^STAT name=(\S+) n=(\d+) min_us=(\d+) avg_us=(\d+) max_us=(\d+)$`

### 3.3. Подієві мітки часу (`EVT`)
Використовуються для вимірювання затримок у багатоетапних сценаріях (час `t_us` — безперервний 64-бітний лічильник мікросекунд на базі `DWT` або апаратного таймера 1 МГц):
```text
EVT t_us=<timestamp_us> name=<event_name>
```
*Стандартні імена подій SmartLock:*
* `btn_b1_press` $\rightarrow$ `btn_b1_handled` (реакція на блокування/розблокування)
* `code_key_press` $\rightarrow$ `code_key_handled` (введення коду доступу)
* `pir_trig` $\rightarrow$ `alarm_triggered` (спрацювання датчика руху HC-SR501)
* `capture_start` $\rightarrow$ `capture_done` (захоплення кадру OV7670)
* `flash_wr_start` $\rightarrow$ `flash_wr_done` (запис журналу або кадру у W25Q64)
* `uart_cmd_rx` $\rightarrow$ `uart_cmd_tx` (обробка вхідної команди)

*Приклад:*
```text
EVT t_us=10234567 name=btn_b1_press
EVT t_us=10234610 name=btn_b1_handled
EVT t_us=10235000 name=capture_start
EVT t_us=10268420 name=capture_done
```
*Регулярний вираз для парсингу:* `^EVT t_us=(\d+) name=(\S+)$`

*Примітка:* рядки журналу подій (`EVT,id=<seq>,t_ms=...,name=<ТИП>,...,flash=ok|err`, `App/sl_journal.c`, FR-12) мають той самий префікс, але після `EVT` — кома, а не пробіл: це не мітки часу, регулярний вираз вище їх не захоплює. Парсер має відбирати рядки за повним виразом, а не за префіксом `EVT`.

### 3.4. Джитер періодичних задач (`JITTER`)
```text
JITTER name=<task_name> period_us=<nom> min_us=<min_err> max_us=<max_err> missed=<cnt>
```
*Приклад:* `JITTER name=security period_us=20000 min_us=-12 max_us=93400 missed=18`

### 3.5. Завантаження процесора (`LOAD`)
Виводиться раз на секунду:
```text
LOAD pct=<0..100>
```
*Приклад:* `LOAD pct=14`

### 3.6. Звіт про використання стека та heap (`MEM`)
Виводиться за командою `MEM` до та після виконання тестового сценарію:
```text
STACK reserved=<bytes> used=<bytes> free=<bytes>
HEAP arena=<bytes> used=<bytes> free=<bytes>
```
*Приклад:*
```text
STACK reserved=2048 used=1384 free=664
HEAP arena=0 used=0 free=0
```

---

### 3.7. Нові рядки ЛР4 (FreeRTOS)

Рядки §3.1–3.6 у ЛР4 лишаються без змін і з тими самими іменами подій. Нові рядки ЛР4 лише
додаються до них. Їх розбирає `scripts/parse_uart_logs.py` (M03). Формати погоджено в рев'ю
K01 (`docs/rtos-design.md`, PR #68).

**Стек кожної задачі** — за командою `MEM`, після рядків ЛР3, один рядок на кожну задачу, разом з `IDLE`
і `Tmr_Svc`, у байтах. `reserved` — розмір стека задачі, `free` — high water mark
(`uxTaskGetSystemState`) × 4, `used = reserved − free`. Стек переривань (MSP, `_Min_Stack_Size` = 4 096 Б) —
рядок з `task=MSP`, з тими самими числами, що рядок ЛР3 `STACK reserved=…` (§3.6), який теж лишається.
Реалізація — `firmware/Core/Src/os_metrics.c` (M01):
```text
STACK task=<ім'я задачі> reserved=<bytes> used=<bytes> free=<bytes>
```
*Приклад* (плата, збірка `b153f2c`, після 1,5 хв роботи; повний вивід — `docs/metrics/os/M01_tasks_mem_b153f2c.txt`):
```text
STACK reserved=4096 used=720 free=3376
HEAP arena=1468 used=1468 free=0
STACK task=Tmr_Svc reserved=1024 used=112 free=912
STACK task=buttons reserved=636 used=156 free=480
STACK task=security reserved=892 used=388 free=504
STACK task=cmd reserved=2044 used=768 free=1276
STACK task=logger reserved=1276 used=720 free=556
STACK task=IDLE reserved=512 used=40 free=472
STACK task=MSP reserved=4096 used=720 free=3376
```
Перші два рядки — рядки ЛР3 (§3.6); у прикладі показано не всі задачі. Ядро вирівнює вершину стека
на 8 Б, тож `reserved` буває на 4 Б менше заданого в `rtos-design.md` (160 слів = 640 Б → 636 Б).
*Регулярний вираз:* `^STACK task=(\S+) reserved=(\d+) used=(\d+) free=(\d+)$`.
Допустимий скорочений варіант (лише high water mark у словах): `STACK task=<ім'я> free_min_words=<слова>`.
Рядок `STACK reserved=…` без `task=` (§3.6) — це стек ЛР3. Сума стеків задач рахується без `MSP`.

**Heap FreeRTOS** — за командою `MEM`, з `xPortGetFreeHeapSize()` і `xPortGetMinimumEverFreeHeapSize()`.
Рядок newlib `HEAP arena=…` (§3.6) лишається поряд, тому heap ОС має інший префікс:
```text
OSHEAP free=<bytes> min_ever_free=<bytes> total=<configTOTAL_HEAP_SIZE>
```
Пік використання = `total − min_ever_free`. heap_4 ініціалізується лише першим `pvPortMalloc`. Поки
жодного виділення не було, тобто всі об'єкти ОС статичні, як у поточній прошивці, рядок показує
`free = min_ever_free = total` і перед ним — коментар:
```text
# OSHEAP: no pvPortMalloc yet (all kernel objects static), heap unused
OSHEAP free=4096 min_ever_free=4096 total=4096
```
У збірці `b153f2c` цього ще не було, і рядок помилково показував `free=0 min_ever_free=0`.
*Регулярний вираз:* `^OSHEAP free=(\d+) min_ever_free=(\d+) total=(\d+)$` (парсер приймає й префікс `HEAP free=`).

**Час CPU по задачах** (run-time stats) — за командою `TASKS`, блок між `TASKS_BEGIN` і `TASKS_END`.
Час рахується від останньої команди `TASKS RESET` (відповідь — `TASKS,reset`), а без неї — від старту.
Одиниця — такти DWT (96 МГц); лічильник 64-бітний, тож за прогін не переповнюється. Задачі йдуть
від вищого пріоритету до нижчого; `pct` — з одним знаком після коми:
```text
TASKS_BEGIN total=<такти від TASKS RESET>
TASK name=<ім'я> prio=<пріоритет> runtime=<такти> pct=<0.0..100.0>
TASKS_END
```
*Приклад* (плата, збірка `b153f2c`, спокій 62 с від `TASKS RESET`, без натискань):
```text
TASKS,reset
TASKS_BEGIN total=5952779024
TASK name=Tmr_Svc prio=7 runtime=0 pct=0.0
TASK name=buttons prio=6 runtime=0 pct=0.0
TASK name=security prio=5 runtime=479111939 pct=8.0
TASK name=fsm prio=4 runtime=176437 pct=0.0
TASK name=cmd prio=3 runtime=14625375 pct=0.2
TASK name=storage prio=3 runtime=1432438 pct=0.0
TASK name=env prio=2 runtime=32896395 pct=0.6
TASK name=logger prio=2 runtime=24968138 pct=0.4
TASK name=camera prio=1 runtime=134726 pct=0.0
TASK name=IDLE prio=0 runtime=5399433998 pct=90.7
TASKS_END
```
Блок містить усі задачі, і `IDLE` теж. Сума `runtime` дорівнює `total` з точністю до кількох сотень
тактів, бо знімок береться не миттєво. `total` / 96 МГц = 62,0 с, що збігається з часом між командами.
*Регулярний вираз:* `^TASK name=(\S+)(?: prio=(\d+))? runtime=(\d+) pct=(<?\d+(?:\.\d+)?)%?$`.
Усередині блоку дозволено й сирий вивід `vTaskGetRunTimeStats` (`ім'я<таб>час<таб>відсоток%`,
`<1%` → 0,5 %). Пробіл в імені (`Tmr Svc`) парсер замінює на `_`.

**Завантаження CPU у ЛР4 (M-05)** — `100 − частка IDLE` з блоку `TASKS`, за сценарій від `TASKS RESET`
до `TASKS`. Парсер рахує його за `runtime`; у прикладі вище це 9,3 %, а `LOAD pct=` у тому самому прогоні — 8–12 %. У порівнянні з ЛР3 беремо
«ЛР3: `LOAD pct=`» проти «ЛР4: `100 − IDLE`». У ЛР3 `LOAD pct=` і є часткою зайнятого CPU, бо прохід циклу
ніхто не витісняв і він не спав. `LOAD pct=` у ЛР4 друкується далі, але це wall-time проходів: у нього
входять витіснення і сон усередині проходу, тож з ЛР3 його не порівнюють (`rtos-design.md` §7.1, п. 2;
погоджено в M01). Тому для ЛР4 є лише середнє за сценарій, а максимуму за вікно 1 с немає.

**Трасування перемикань** (`traceTASK_SWITCHED_IN`) — необов'язкове, між `TRACE_BEGIN` і `TRACE_END`:
```text
TRACE t_us=<64-бітний час DWT> task=<ім'я>
```
*Регулярний вираз:* `^TRACE t_us=(\d+) task=(\S+)$`.

**Паритет вимірювань.** Під час S1–S3 трасування й автоматичний вивід `TASKS` вимкнені прапорцем
збірки. Їх вмикають лише в окремих прогонах, щоб друк не додавав навантаження, якого не було в ЛР3.
Команди `TASKS` і `MEM` на час збору зупиняють планувальник (`uxTaskGetSystemState`), тому їх надсилають
лише до і після вимірювань: `TASKS RESET` — на початку сценарію, `TASKS` і `MEM` — наприкінці.

**Імена `STAT` у ЛР3 і ЛР4.** `STAT name=<задача>` друкується з іменами задач FreeRTOS. Для
порівняння парсер зіставляє імена ЛР3 так: `uart` → `cmd` + `logger`, `mem` → `logger`,
`loop` → немає відповідника (у ЛР4 немає головного циклу). Решта імен збігаються.


### 3.8. Нові рядки ЛР5 (QP/C): `QSTAT`, `TASKS` і `STACK` задач AO

Рядки §3.1–3.7 не змінюються. Кожен AO — задача FreeRTOS з ім'ям із `QActive_setAttr(…, TASK_NAME_ATTR, …)`,
тому `TASKS` і `STACK task=` (§3.7) без змін показують кожен AO під його ім'ям (методичка ЛР5 §8.2, §8.3).

**Черги, пули, втрати** — за командою `QSTAT` (I02, методичка ЛР5 §8.4; `firmware/Core/Src/qp_metrics.c`).
`QSTAT RESET` (відповідь `QSTAT,reset`) скидає черги AO і черги відкладених подій; мінімум пулів QF
скинути не дає — він рахується від старту МК, тож для прогону пули дивляться після `RESET` плати.
```text
QUEUE <AO> max_used=<n>/<довжина черги>
DEFER <AO> min_free=<n>/<місткість>
POOL <номер> min_free=<n>/<блоків>
LOST lines=<n> logs=<n>
```
*Приклад* (плата, збірка `2f868a8` — гілка I02 до H04 / H05, тож задачі ЛР4 `logger`, `env` ще є, а `QSTAT`
обробляє `cmd`; простій 1 хв після `RESET`, команди `TASKS`, `MEM`, `QSTAT`; в `MEM` показано лише рядки AO):
```text
TASK name=I2cBus prio=8 runtime=372687520 pct=14.2
TASK name=Flash prio=5 runtime=37899 pct=0.0
TASK name=Storage prio=4 runtime=21030 pct=0.0
TASK name=LogSink prio=3 runtime=19345 pct=0.0
TASK name=QpProbe prio=1 runtime=53396 pct=0.0
TASK name=IDLE prio=0 runtime=2230878240 pct=84.8
STACK task=I2cBus reserved=1020 used=324 free=696
STACK task=Flash reserved=1020 used=440 free=580
STACK task=Storage reserved=1404 used=628 free=776
STACK task=LogSink reserved=1276 used=548 free=728
STACK task=QpProbe reserved=636 used=156 free=480
QUEUE I2cBus max_used=1/8
QUEUE Flash max_used=1/8
QUEUE Storage max_used=1/16
QUEUE LogSink max_used=1/12
QUEUE QpProbe max_used=1/4
DEFER Storage min_free=16/17
DEFER Storage_cmd min_free=5/5
POOL 1 min_free=28/32
POOL 2 min_free=7/8
LOST lines=0 logs=0
```
У простої кожна черга AO мала щонайбільше одну подію, у пулах лишалось 28 / 32 і 7 / 8 блоків. Повний вивід
`TASKS` / `MEM` містить і задачі ЛР4 (`buttons`, `security`, `fsm`, `cmd`, `env`, `logger`, `camera`, `Tmr_Svc`).
`I2cBus` з 14,2 % CPU у простої — це обміни з MPU-6050 кожні 20 мс, які в ЛР4 виконувала сама задача `security`
(7,7 % у `S1-rtos-r2`); тепер `security` лише чекає `BUS_DONE` (0,4 %). Чому разом виходить більше, ніж у ЛР4, — розбір у S1 ЛР5. Після H04 `QSTAT` переходить у таблицю
команд `Console` (`console_bridge.c`) без зміни формату.
* `QUEUE` — найбільша кількість подій у черзі AO. Порт `ports/freertos` не підтримує `QActive_getQueueMin()`,
  тому її ловить `traceQUEUE_RECEIVE` (`FreeRTOSConfig.h`, `SL_QP_QUEUE_TRACE = 1`): кількість росте, поки задача
  AO не працює, і зменшується, лише коли вона забирає подію, тож максимум у момент забирання й є найбільшою
  заповненістю (разом із подією, яку забирають). Рядки — від вищого пріоритету AO до нижчого; черга з'являється
  після `BSP_traceAo()` у `bsp.c`.
* `DEFER` — мінімальний запас черги відкладених подій (`deferQ.nMin`); місткість = довжина + 1 (`frontEvt`).
  Чергу реєструє її AO через `BSP_traceDefer()` (`ao.h`): `Storage` — `DEFER Storage` (записи журналу, `recs`)
  і `DEFER Storage_cmd` (команди журналу, `cmds`).
* `POOL` — `QF_getPoolMin()`, номер пулу — порядок `QF_poolInit()` (за зростанням блоку, `qp-design.md` §5.3).
* `LOST lines=` — рядки логу, які AO не змогли передати (`AoLog_Rejected()`: немає блоку в пулі або місця в черзі
  `Console`); `logs=` — записи журналу, відкинуті через повну чергу (`SmartLock_JournalDropped()`).
* `max_used` = довжина або `min_free = 0` означає: наступна подія дала б `Q_onError` або втрату.

*Регулярні вирази:* `^QUEUE (\S+) max_used=(\d+)/(\d+)$`, `^DEFER (\S+) min_free=(\d+)/(\d+)$`,
`^POOL (\d+) min_free=(\d+)/(\d+)$`, `^LOST lines=(\d+) logs=(\d+)$`.

Наприкінці прогонів ЛР5: `--end "STATS,MEM,TASKS,QSTAT"` (`docs/lab_5/qp-scenarios.md`).

### 3.9. Метрики часу ЛР5: очікування ресурсу, джитер, реакція, хронологія AO (I03)

Ті самі методи, що в ЛР3–ЛР4 (DWT, `EVT`, службові піни; методичка ЛР5 §8.1–8.2). Рядки й імена не змінюються —
міняється лише місце виміру в AO.

**Очікування доступу до шини** — у клієнті від надсилання `BUS_REQ` / `FLASH_REQ` до отримання `BUS_DONE` /
`FLASH_DONE` (`App/ao/ao_meter.h`; аналог очікування м'ютекса `mI2c` / `mSpi` у ЛР4). Підсумок — у `STATS`:
```text
DIAG name=i2cbus … wait_avg_us=<мкс> wait_max_us=<мкс> lock_timeouts=<n> wait_n=<n>
DIAG name=flash … wait_avg_us=<мкс> wait_max_us=<мкс> … storage_held=<n> wait_n=<n>
```
`wait_n` — кількість запитів у підсумку (без нього середнє не порівняти з `lab4`). `DIAG name=flash` — очікування
задач ЛР4 через місток; очікування самого `Storage` — `flash_wait_max_us` у `Storage_stats()`.
Пара `EVT` на кожен запит — лише у вимірювальній збірці `EXTRA_DEFS="-DSL_WAIT_EVT=1"`: у S3 це сотні рядків
за секунду (MPU-6050 кожні 20 мс, сторінки кадру), і в звичайній прошивці вони навантажили б UART, чого немає
в `lab4` (там очікування `mI2c` — теж лише підсумком, `comparison.md`). Мітки часу беруться з DWT у момент
запиту й відповіді, а друкуються після відповіді, тож друк вимір не зсуває:
```text
EVT t_us=<запит> name=bus_req            EVT t_us=<відповідь> name=bus_done             # задачі ЛР4 через I2cBus
EVT t_us=<запит> name=flash_req          EVT t_us=<відповідь> name=flash_done           # задачі ЛР4 через Flash
EVT t_us=<запит> name=flash_req_storage  EVT t_us=<відповідь> name=flash_done_storage   # AO Storage
```
Обробка: `python3 scripts/parse_uart_logs.py <лог> --pair bus_req:bus_done` (і так само для інших пар).
Задачі ЛР4 ходять до шини по черзі (м'ютекс містка), тому їхні пари не перекриваються; AO-клієнт, чиї запити
можуть іти одночасно з іншими, отримує власні імена (`<ресурс>_req_<клієнт>`), як `Storage`.

**Джитер `security`** — рядок `JITTER name=security …` (§3.4) без змін. Рахує `Sched_RunTask()` на початку
проходу періоду: у задачі ЛР4 — одразу після `vTaskDelayUntil()`, в AO `Security` (K04) — на початку обробки
`TICK_SIG` (методичка ЛР5 §8.1). Те саме для `env` (`ENV_TICK_SIG`).

**Реакція на B1** — як у ЛР4 (§3.3): t0 — мітка DWT в EXTI ISR (`ev_mark`, `platform_io.c`; незалежно — фронт
PC13 на аналізаторі), t1 — в обробнику: імпульс на PB1 `PROBE_REACT` і пара `EVT … btn_b1_press` /
`btn_b1_handled`, підсумок `STAT name=btn_b1_lat`. Так само `pir_trig` / `pir_handled`. В AO `Buttons` /
`Security` (K03, K04) це той самий виклик, що в `take()` (`app_tasks.c`), — в обробнику події від ISR.

**Хронологія AO** (для діаграми послідовності, §8.2) — збірка `EXTRA_DEFS="-DSL_QP_PRIO_TRACE=1"`:
`traceTASK_SWITCHED_IN` виводить пріоритет задачі, що отримала CPU, двійковим кодом на 4 піни (`bsp.c`,
`BSP_TracePrio`). Рівнів 0…10 (`IDLE` = 0, AO 1…9, вікно зйомки Camera = 10), тому 4 біти, а не 3, як у прикладі
методички. Несумісна із `SL_RTOS_TRACE`, `SL_OS_COST` і збірками сценаріїв ОС (`#error`). Канали аналізатора
(пропозиція I03, погодити з Собковичем):

| Біт | Пін | Роз'єм | Канал (пропозиція) |
|---|---|---|---|
| 0 | PB0 | A3 (CN7-34) | D0 |
| 1 | PB7 | CN7-21 | D1 |
| 2 | PB3 | CN10-31 (D3; SWO не використовується) | D2 |
| 3 | PA15 | CN7-17 (JTDI; SWD — PA13 / PA14) | D3 |

Решта каналів — як у S3 (`baseline-lab4.md` §1.2): B1 PC13, PB1 `PROBE_REACT`, PB2 `PROBE_CAMERA`, PIR PA0 або
UART TX. У PulseView — декодер **Parallel** (D0…D3, без такту, `wordsize` 4): значення шини = пріоритет задачі,
пріоритети AO — `firmware/App/ao.h` (`enum AoPrio`), задач ЛР4, що ще не стали AO, — `app_rtos_cfg.h`. `uxPriority` —
поточний пріоритет: під успадкуванням м'ютекса видно піднятий рівень. Вартість — два записи BSRR на перемикання
(≈ 0,1 мкс), але збірка вимірювальна: у S1–S3 і порівняльній таблиці її не використовують.

*Приклади з плати* — після прогону (I03): `DIAG name=i2cbus` / `flash` зі `STATS`, пари з `SL_WAIT_EVT=1`, запис
`SL_QP_PRIO_TRACE=1` у `docs/captures/qp/`.

---

## 4. Сценарії тестування для збору метрик

Усі вимірювання виконуються на одній і тій самій збірці прошивки (однаковий `git` у банері `BUILD` та частота UART):

1. **S1 — Простій (Idle):** Система увімкнена, подій доступу немає, камера та запис у Flash неактивні, працюють лише базові періодичні опитування та фоновий цикл.
2. **S2 — Номінальний режим (PRD):** Типова робота замка згідно з вимогами PRD: регулярне опитування сенсорів (MPU-6050, DHT11, BMP180, геркон), поодинокі натискання кнопок/спрацювання PIR, періодичний запис подій у журнал W25Q64.
3. **S3 — Найгірший випадок (Worst-case):** Одночасне накладання всіх важких операцій: захоплення кадру з OV7670 + стирання сектора / запис у W25Q64 + безперервний потік команд по UART + серія зовнішніх подій (натискання кнопки `PC13` / спрацювання `PIR` щонайменше 30–50 разів у випадкові моменти).
4. **Додаткові стрес-сценарії (п. 6.2 методички):**
   * Відмова пристрою на шині I2C1 (від'єднання сенсора або замикання SDA на GND) — вимірювання часу блокування на `Timeout`.
   * Потік команд по UART без пауз під час захоплення кадру — підрахунок втрачених байтів (`ORE` / переповнення кільцевого буфера).
   * Пошук точки зламу — підвищення частоти опитування сенсорів / частоти команд до порушення дедлайнів PRD.
   * Тривалий прогін у режимі S2 (від 60 хв) — перевірка переповнення 32-бітного `DWT` (кожні ~44.74 с) та стабільності пам'яті.

---

## 5. Шаблон зведеної таблиці результатів

| Метрика | S1 (Простій) | S2 (Номінал) | S3 (Пік, max) | Вимога PRD / Теорія | Спосіб виміру | Вердикт |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| Період головного циклу $T_{\text{loop}}$, max | — | — | — | — | DWT | — |
| Затримка реакції на кнопку B1 (`PC13`), max | — | — | — | $\le$ PRD | DWT + PulseView | — |
| Затримка реакції на PIR (`PA0`), max | — | — | — | $\le$ PRD | DWT + PulseView | — |
| Джитер задачі `security` (MPU-6050/PIR/геркон), max | — | — | — | $\le$ PRD | DWT | — |
| Час захоплення кадру OV7670 | — | — | — | Теоретичні оцінки | DWT + PulseView | — |
| Час запису/стирання W25Q64 | — | — | — | Datasheet / теоретичні оцінки | DWT | — |
| Завантаження CPU, avg / max | — | — | — | $< 100\%$ | DWT (`LOAD`) | — |
| Використання Flash / Static RAM | — | — | — | $\le 512$ КБ / $\le 128$ КБ | Linker map | — |
| Глибина стека (Static / Painted) | — | — | — | Запас $> 20\%$ | `-fstack-usage` + Paint | — |
