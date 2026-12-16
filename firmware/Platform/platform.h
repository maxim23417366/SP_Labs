/**
  ******************************************************************************
  * @file    platform.h
  * @brief   Публічний інтерфейс шару Platform для App/.
  *
  *          Не включає HAL і заголовки CubeMX: App/ отримує шини лише як
  *          dev_i2c_bus_t / dev_spi_bus_t і передає їх драйверам з Devices/.
  ******************************************************************************
  */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dev_bus.h"

/* I2C1: MPU-6050, GY-89, OV7670 */
const dev_i2c_bus_t *Platform_SensorI2c(void);

/* ---- ЛР3: відновлення I2C1 після збою (docs/lab_3/driver-audit.md, дефект 2) ------
 * Шина відновлюється сама: перед зверненням, якщо лінія SCL/SDA у нулі або
 * периферія вважає шину зайнятою, і після звернення, що завершилось помилкою
 * шини чи тайм-аутом. Відновлення: до 9 тактів SCL, поки ведений не відпустить
 * SDA, умова STOP (I2C-bus specification UM10204, розд. 3.1.16 «Bus clear»),
 * скидання і повторна ініціалізація I2C1. Триває десятки мікросекунд; якщо
 * лінії так і не піднялись (немає живлення / підтяжок), звернення одразу
 * повертає DEV_ERR_BUS, а не чекає 25 мс у HAL. Платформа нічого не друкує —
 * лічильники читає App/. */
typedef struct
{
  uint32_t attempts;     /* скільки разів запускалось відновлення */
  uint32_t recovered;    /* після відновлення обидві лінії в одиниці, I2C1 готова */
  uint32_t failed;       /* лінії лишились у нулі */
  uint32_t fast_fail;    /* звернень, відхилених без виклику HAL (шина недоступна) */
  uint32_t lock_timeouts;/* ЛР4 (H02): не дочекались м'ютекса mI2c (шину тримала інша задача) */
} platform_i2c_stats_t;

/* Примусове відновлення (стендова команда, тести). DEV_OK — шина вільна. */
dev_status_t Platform_I2cRecover(void);
void         Platform_I2cStats(platform_i2c_stats_t *out);

/* ---- ЛР5: I2C1 для AO I2cBus ---------------------------------------------------
 * Те саме, що Platform_SensorI2c() / Platform_Sccb*(), але без м'ютекса mI2c і без
 * прихованого відновлення: шину чіпає лише I2cBus, і він сам вирішує, коли
 * відновлювати (стан fault). Несправна шина — DEV_ERR_BUS за ≈ 0,1 мс. */
dev_status_t Platform_BusWrite(uint8_t addr7, const uint8_t *data, size_t len);
dev_status_t Platform_BusReadReg(uint8_t addr7, uint8_t reg, uint8_t *data, size_t len);
dev_status_t Platform_BusSccbRead(uint8_t addr7, uint8_t reg, uint8_t *val);
dev_status_t Platform_BusProbe(uint8_t addr7);
dev_status_t Platform_BusRecover(void);

/* Задачі ЛР4, доки вони не стали AO: Platform_SensorI2c(), Platform_Sccb*() і Platform_I2cProbe()
 * після старту ядра йдуть сюди. true — обмін виконав AO I2cBus, результат у *st;
 * false — власника ще немає (до старту ядра), Platform звертається до HAL сам.
 * Слабка версія повертає false, сильна — Core/Src/bus_bridge.c. */
typedef enum
{
  PLATFORM_BUS_WRITE = 0,
  PLATFORM_BUS_READ_REG,
  PLATFORM_BUS_SCCB_READ,
  PLATFORM_BUS_PROBE
} platform_bus_op_t;
bool Platform_BusOwnerXfer(platform_bus_op_t op, uint8_t addr7, uint8_t reg, uint8_t *data,
                           size_t len, dev_status_t *st);

/* SPI2 з програмним CS#: W25Q64 */
const dev_spi_bus_t *Platform_FlashSpi(void);

/* ЛР5 (H03): та сама шина без м'ютекса mSpi — для AO Flash, єдиного, хто чіпає SPI2 після старту ядра */
const dev_spi_bus_t *Platform_FlashSpiOwner(void);

/* JEDEC ID через AO Flash (команда «l»). false — власника немає, читати через HAL. Слабка
 * версія — periph_check.c, сильна — Core/Src/storage_bridge.c */
bool Platform_FlashOwnerJedec(uint8_t id[3]);

void     Platform_DelayMs(uint32_t ms);
uint32_t Platform_Millis(void);

/* Лічильник тактів ядра (DWT CYCCNT) для вимірювання тривалості операцій.
 * Різниця двох значень коректна і після одного переповнення (при 96 МГц —
 * інтервали до ~44 с). Platform_CyclesToUs() переводить різницю в мікросекунди. */
uint32_t Platform_Cycles(void);
uint32_t Platform_CyclesToUs(uint32_t cycles);

/* ЛР3 (I02): частота ядра HCLK, Гц (96 МГц) — для перерахунку періодів задач у такти */
uint32_t Platform_CpuHz(void);

/* ---- ЛР3 (I05): службові GPIO для логічного аналізатора (методичка §5.3) ---------
 * Усі чотири канали — на порту GPIOB, тому один запис у BSRR = один фронт.
 * Піни вільні за docs/pinout.md (PB0 звільнено в ЛР2, PB1/PB2/PB12 не
 * використовуються); налаштовує їх виходами Platform_IoInit(). */
#define PLATFORM_PROBE_LOOP     0U   /* PB0  (A3)      — прохід Super Loop        */
#define PLATFORM_PROBE_REACT    1U   /* PB1  (CN10-24) — цикл забрав подію з ISR (реакція) */
#define PLATFORM_PROBE_CAMERA   2U   /* PB2  (CN10-22) — захоплення кадру (I09); до того задача security */
#define PLATFORM_PROBE_STORAGE  3U   /* PB12 (CN10-16) — запис кадру у Flash (I09); до того задача env  */
#define PLATFORM_PROBE_COUNT    4U

#if defined(STM32F411xE) && !defined(PLATFORM_PROBE_FUNCTIONS)
/* На платі — один запис у GPIOB->BSRR без HAL і без виклику функції
 * (RM0383: GPIOB = 0x40020400, BSRR = +0x18). Так platform.h лишається без
 * заголовків HAL, а вимір додає лише кілька тактів. */
#define PLATFORM_GPIOB_BSRR     (*(volatile uint32_t *)0x40020418UL)
#define PLATFORM_PROBE_PIN(ch)  ((ch) == 0U ? 0U : (ch) == 1U ? 1U : (ch) == 2U ? 2U : 12U)
#define PROBE_ON(ch)            (PLATFORM_GPIOB_BSRR = (1UL << PLATFORM_PROBE_PIN(ch)))
#define PROBE_OFF(ch)           (PLATFORM_GPIOB_BSRR = (1UL << (PLATFORM_PROBE_PIN(ch) + 16U)))
#else
/* На ПК (хостові тести) — функція, яку реалізує fake_platform. */
void Platform_ProbeWrite(unsigned ch, unsigned level);
#define PROBE_ON(ch)            Platform_ProbeWrite((ch), 1U)
#define PROBE_OFF(ch)           Platform_ProbeWrite((ch), 0U)
#endif

/* ---- ЛР3 (I04): мітки часу подій із переривань EXTI ------------------------------------------
 * ISR лише запам'ятовує такт ПЕРШОГО фронту і ставить прапорець. Наступні фронти,
 * поки цикл не забрав подію, рахуються як overrun (дребезг або повільний цикл). */
typedef enum
{
  PLATFORM_EV_LOCK_B1 = 0,   /* USER B1, PC13, спадний фронт  (EXTI15_10) */
  PLATFORM_EV_PIR,           /* HC-SR501, PA0, наростаючий     (EXTI0)     */
  PLATFORM_EV_MPU_INT,       /* MPU-6050 INT, PB5, наростаючий (EXTI9_5)   */
  PLATFORM_EV_COUNT
} platform_event_t;

/* 1 — подія була: *t_cycles = такт DWT з ISR, прапорець знято. 0 — події немає. */
int      Platform_TakeEvent(platform_event_t ev, uint32_t *t_cycles);

/* ЛР4 (K03): хто розбудив задачу з EXTI. Значення — номер біта сповіщення. */
typedef enum
{
  PLATFORM_IRQ_B1 = 0,   /* USER B1 (PC13)            → buttons */
  PLATFORM_IRQ_KEY,      /* кнопка коду, фронт у кільці → buttons */
  PLATFORM_IRQ_PIR,      /* PIR (PA0)                 → security */
  PLATFORM_IRQ_MPU_INT,  /* MPU_INT (PB5)             → security */
  PLATFORM_IRQ_COUNT
} platform_irq_src_t;

/* Викликається з ISR EXTI після того, як мітку часу (ev_mark) і кільце фронтів кнопок оновлено.
 * Сильна реалізація — Core/Src/app_rtos.c (xTaskNotifyFromISR + portYIELD_FROM_ISR);
 * слабка за замовчуванням (platform_io.c) нічого не робить. Не друкувати, не блокувати. */
void     Platform_IrqWake(platform_irq_src_t src);
uint32_t Platform_EventOverruns(platform_event_t ev);

/* ---- ЛР3 (issue #51), ЛР4 (K06, issue #54): фронти кнопок коду з EXTI ----------------
 * Кнопки коду (BTN_1..BTN_4) мають EXTI на обидва фронти. ISR рівень піна НЕ читає й про
 * натискання / відпускання не вирішує: вона лише кладе в кільце кожен фронт з моментом
 * (такт DWT і мілісекунди). Причина (#54): запізніла ISR (після вікна маски ~1,7 мс під
 * час зйомки) читала перехідний рівень посеред дребезгу, і натискання губилося. Рішення
 * приймає App/ (sl_buttons.c): серія фронтів закінчилась, коли тиша тривала не менше
 * антидребезгу, і лише тоді один раз читається стабільний рівень (Platform_ReadInputs). */
typedef struct
{
  uint8_t  btn;     /* 0..3 = BTN_1..BTN_4 (PLATFORM_IN_BTN1..4) */
  uint32_t t_cyc;   /* такт DWT фронту (шкала Platform_Cycles()) */
  uint32_t t_ms;    /* Platform_Millis() у момент фронту (під час читання ліній кадру
                     * SysTick замаскований і мілісекунди майже стоять — порядок і
                     * проміжки між фронтами рахувати за тактами) */
} platform_key_edge_t;

#define PLATFORM_KEY_COUNT        4U    /* кнопок коду */
#define PLATFORM_KEY_EDGE_QUEUE   32U   /* місць у кільці фронтів, степінь двійки (одне — порожнє) */

/* Пачка фронтів однієї кнопки, що не влізла в кільце (завади сервопривода дають сотні фронтів
 * за мілісекунди): ISR не губить її, а запам'ятовує, що на кнопці були фронти від first до
 * last. Скільки їх було і яким став рівень, невідомо — App вирішує це як для звичайної серії:
 * тиша TBD_BTN_DEBOUNCE_MS, далі одне читання рівня. */
typedef struct
{
  uint8_t  btn;
  uint32_t first_cyc;
  uint32_t first_ms;
  uint32_t last_cyc;
  uint32_t last_ms;
} platform_key_burst_t;

/* 1 — фронт забрано з кільця в *e (найстаріший першим), 0 — кільце порожнє. */
int      Platform_TakeKeyEdge(platform_key_edge_t *e);
/* Пачка однієї кнопки, що не влізла в кільце: 1 — забрано в *b, 0 — немає. Викликати після
 * Platform_TakeKeyEdge (фронти в кільці старші за пачку). */
int      Platform_TakeKeyBurst(platform_key_burst_t *b);
/* Скільки пачок почалось через повне кільце (діагностика key_burst). */
uint32_t Platform_KeyBurst(void);
/* Усі фронти кнопки коду btn (0..3) від старту, разом із пачками (діагностика edges=). */
uint32_t Platform_KeyEdgeCount(uint8_t btn);
/* App: пачку закрито без читання рівня (задача не встигла), її підсумок невідомий. */
void     Platform_KeyNoteLost(void);
/* Скільки разів втрата могла вплинути на рішення (key_lost). Після K06 це лише
 * Platform_KeyNoteLost() і фронт з хибним номером кнопки; повне кільце сюди не потрапляє. */
uint32_t Platform_KeyLost(void);

/* Скільки разів прийом USART2 втратив байти. З прийомом через DMA (uart_rx.c) це
 * переповнення кільця UART_RX_BUF: програма не читала ~356 мс під потоком байтів.
 * Кожна втрата — один PLATFORM_UART_LOST з Platform_UartGetChar(). */
uint32_t Platform_UartOverruns(void);

/* Найбільше байтів, що чекали в кільці прийому (з UART_RX_BUF = 4096) — наскільки
 * близько потік команд підійшов до втрат */
uint32_t Platform_UartRxPeak(void);

/* ---- ЛР3 (I06): пам'ять (методичка §5.4) -------------------------------------------- */

/* Заповнює зарезервований стек (_estack - _Min_Stack_Size .. SP) шаблоном
 * 0xDEADBEEF. Викликати першим рядком main(). */
void     Platform_StackPaint(void);
/* Найглибше використання стека з моменту фарбування, байт. Дорівнює
 * Platform_StackReservedBytes() — стек вийшов за резерв (див. docs/superloop.md §5). */
uint32_t Platform_StackUsedBytes(void);
uint32_t Platform_StackReservedBytes(void);

typedef struct
{
  uint32_t arena;   /* скільки heap забрано в системи (sbrk) — фактично пік */
  uint32_t used;    /* зайнято блоками malloc зараз */
  uint32_t free;    /* вільно всередині arena */
} platform_heap_t;

void Platform_HeapInfo(platform_heap_t *heap);

/* Перевірка периферії МК з ЛР1 (periph_check): ініціалізація, тактування,
 * скан I2C, JEDEC ID, ШІМ. Викликати один раз після MX_*_Init(). */
void Platform_BringUp(void);

/* Періодична частина periph_check: опитування шин і індикація на LD2. */
void Platform_Poll(void);

/* ---- Стенд ЛР2: входи, DHT11, серво, камера, команди з UART ---------------- */

/* Біти Platform_ReadInputs(): сирі рівні пінів (1 = HIGH). Кнопки й геркон
 * мають pull-up (у МК, у B1 — на платі), тому «натиснуто / замкнено» = 0. PIR: 1 = рух. */
#define PLATFORM_IN_BTN1   (1UL << 0)   /* червона, PA9  (D8)  */
#define PLATFORM_IN_BTN2   (1UL << 1)   /* зелена,  PA1  (A1)  */
#define PLATFORM_IN_BTN3   (1UL << 2)   /* синя,    PA4  (A2)  */
#define PLATFORM_IN_BTN4   (1UL << 3)   /* жовта,   PA7  (D11) */
#define PLATFORM_IN_LOCK   (1UL << 4)   /* кнопка LOCK = USER B1 на Nucleo, PC13 (замість тумблера на PB0) */
#define PLATFORM_IN_DOOR   (1UL << 5)   /* геркон ORD324,   PB4 (D5) */
#define PLATFORM_IN_PIR    (1UL << 6)   /* HC-SR501 OUT,    PA0 (A0) */
#define PLATFORM_IN_MPUINT (1UL << 7)   /* MPU-6050 INT,    PB5 (D4) */

/* Налаштовує те, чого немає в CubeMX-конфігурації ЛР1: PB4 (геркон) і PB6
 * (DHT11, open-drain), лічильник тактів DWT для мікросекундних таймінгів. */
void     Platform_IoInit(void);
uint32_t Platform_ReadInputs(void);

/* DHT11 на PB6 (D10): старт-імпульс, відповідь датчика, 40 тривалостей HIGH у мкс.
 * DEV_ERR_TIMEOUT — датчик не відповів або обірвав передачу. */
dev_status_t Platform_Dht11Capture(uint16_t high_us[40]);

/* ЛР5: те саме двома кроками для AO Env, без очікування всередині. Start опускає лінію;
 * через 18–20 мс (часова подія) Read виконує обмін ≈ 5 мс. DEV_ERR_STATE — камера саме
 * читає кадр, обмін не почато, лінія лишилась у LOW: повторити пізніше. */
void         Platform_Dht11Start(void);
dev_status_t Platform_Dht11Read(uint16_t high_us[40]);

/* Ширина імпульсу ШІМ серво (TIM3 CH1, PA6), мкс. Період 20 мс задає CubeMX. */
void     Platform_ServoSetPulseUs(uint32_t us);
uint32_t Platform_ServoPulseUs(void);
uint32_t Platform_ServoFreqHz(void);

/* SCCB (OV7670): запис регістру, потім окремою транзакцією читання — без
 * repeated START, як вимагає специфікація SCCB. */
dev_status_t Platform_SccbRead(uint8_t addr7, uint8_t reg, uint8_t *val);
dev_status_t Platform_SccbWrite(uint8_t addr7, uint8_t reg, uint8_t val);

/* Кількість фронтів VSYNC камери (PC8, EXTI) з моменту старту. */
uint32_t Platform_VsyncCount(void);

/* Скан однієї адреси I2C1 (START, addr+W, STOP). DEV_ERR_NACK — немає ACK. */
dev_status_t Platform_I2cProbe(uint8_t addr7);

/* Один прийнятий з USART2 символ (0..255), PLATFORM_UART_NONE, якщо нічого не прийшло,
 * або PLATFORM_UART_LOST — на цьому місці потоку байти загублено (рядок, у який
 * вони входили, зіпсований). Байти приймає DMA незалежно від циклу і __disable_irq(). */
#define PLATFORM_UART_NONE   (-1)
#define PLATFORM_UART_LOST   (-2)
int Platform_UartGetChar(void);

/* ЛР5: вивід для AO Console — кільце uart_tx.c без м'ютекса і без очікування. Write приймає
 * len ≤ Platform_UartTxFree() байтів і одразу повертається; відправляє переривання TXE. */
uint32_t Platform_UartTxFree(void);
void     Platform_UartTxWrite(const char *text, size_t len);

/* ЛР5 (H04): хто володіє USART2 після старту ядра (AO Console, Core/Src/console_bridge.c). Без
 * власника — до старту ядра — усе працює, як у ЛР4. FATAL і друк з місць, де спати не можна,
 * завжди йдуть в обхід власника. */
typedef struct
{
  void (*rx_isr)(void);                          /* DMA HT / TC або IDLE: є нові байти */
  void (*tx_isr)(void);                          /* у кільці TX з'явилось місце */
  void (*write)(const char *text, size_t len);   /* printf задачі: рядок або його частина; може чекати */
  int  (*get_char)(void);                        /* замість байтів UART у Platform_UartGetChar() */
} platform_uart_owner_t;
void Platform_UartSetOwner(const platform_uart_owner_t *owner);

/* Розбудити задачу, що чекає в Platform_UartRxWait() */
void Platform_UartRxKick(void);

/* ЛР4 (H03): задача cmd чекає нових байтів, не крутячи цикл. Повертається, щойно
 * DMA записав половину кільця або лінія RX замовкла (IDLE — кінець команди), або
 * через timeout_ms. Байти, що прийшли до виклику, теж будять одразу (лічильник
 * сповіщень). Чекає завжди одна й та сама задача — та, що викликала першою.
 * До старту планувальника повертається одразу. */
void Platform_UartRxWait(uint32_t timeout_ms);

/* ЛР4 (H03): printf / puts / putchar з кількох задач не перемішують рядки. Лінкер
 * підміняє їх (--wrap, firmware.mk) обгортками з uart_os.c: перший символ рядка
 * бере м'ютекс mUartTx, «\n» — віддає. Рядок, складений з кількох printf (журнал:
 * «EVT,id=…» + «,ref=…» + «,flash=…\r\n»), так само цілий. Задача, що чекала
 * м'ютекса довше за тайм-аут, друкує без нього і рахується тут. */
uint32_t Platform_UartTxLockTimeouts(void);

/* Вмикає/вимикає періодичний трафік ЛР1 (I2C + JEDEC кожні 500 мс). */
void Platform_SetLoopTraffic(int on);

/* ---- камера OV7670: програмне захоплення кадру через DVP GPIO ------------------------
 * STM32F411 не має DCMI: байти читаються з GPIOC (D0..D7 = PC0..PC7, VSYNC = PC8,
 * HREF = PC10) за фронтом PCLK (PA10). Виклик БЛОКУЄ процесор на весь кадр —
 * це свідомий предмет вимірювань ЛР3 (docs/camera.md). */
typedef enum
{
  PLATFORM_CAM_OK = 0,
  PLATFORM_CAM_ERR_ARG,
  PLATFORM_CAM_ERR_OVERFLOW,        /* буфер менший за кадр */
  PLATFORM_CAM_ERR_VSYNC_TIMEOUT,   /* немає кадрової синхронізації */
  PLATFORM_CAM_ERR_HREF_TIMEOUT,    /* лінія не почалась вчасно */
  PLATFORM_CAM_ERR_PCLK_TIMEOUT,    /* PCLK не тактує */
  PLATFORM_CAM_ERR_SHORT_FRAME      /* хоча б одна лінія коротша за очікувану */
} platform_cam_status_t;

typedef struct
{
  uint16_t width;
  uint16_t height;
  uint8_t  bytes_per_pixel;
  uint8_t  irq_lock_per_line;   /* 1 — переривання маскуються на час однієї лінії */
  uint8_t  skip;                /* K04: 1 — читати кожен 2-й піксель і кожну 2-гу лінію (0 — усе, як у ЛР3).
                                 * Буфер отримує (width + 1) / 2 × (height + 1) / 2 пікселів; PCLK тактує і для
                                 * пропущених пікселів, тож лінія триває стільки ж, а лінії без читання йдуть
                                 * БЕЗ маскування переривань: маскованого часу вдвічі менше. */
  uint32_t vsync_timeout_us;    /* очікування кожного фронту VSYNC */
  uint32_t vsync_min_us;        /* коротший імпульс VSYNC — завада, а не початок кадру (0 — без фільтра) */
  uint32_t href_timeout_us;     /* очікування початку кожної лінії */
  uint32_t pclk_spin_max;       /* ітерацій очікування фронту PCLK */
  /* K04: точки, у яких App встигає втрутитись у зйомку (Platform не знає про ОС — лише викликає;
   * NULL — нічого). Порядок: пошук VSYNC (без хуків: нічого не маскується) → on_frame_start →
   * [лінія: HREF, маска, байти, зняття маски → on_line_end] × N → on_frame_end.
   * on_frame_start / on_frame_end — парні: якщо кадр не почався (VSYNC_TIMEOUT), не викликається
   * жодна; якщо on_frame_start викликано, on_frame_end — за будь-якого результату. on_line_end —
   * одразу після зняття маски читаної лінії (початок проміжку ≈ 6,7 мс), лише коли лінія пройшла
   * без помилки; для пропущених ліній режиму skip не викликається. Хуки виконуються з
   * увімкненими перериваннями, тож можуть тривати, але лише в проміжку: кожен викликач відповідає
   * за те, щоб вкластись у ≈ 6,7 мс до наступної лінії. */
  void (*on_frame_start)(void);
  /* next_line_us — скільки мкс до фронту HREF наступної лінії (за кроком ліній, виміряним DWT);
   * 0 — оцінки немає (перша лінія, щойно пізній прихід). Хук мусить повернути керування раніше:
   * пізній прихід = початок лінії втрачено (late_lines, short_frame). */
  void (*on_line_end)(uint32_t next_line_us);
  void (*on_frame_end)(void);
} platform_cam_cfg_t;

typedef struct
{
  uint32_t bytes;          /* скільки байт пікселів прийнято */
  uint16_t lines;
  uint16_t short_lines;
  uint16_t vsync_glitches; /* відкинуто коротких імпульсів VSYNC (завади, лог 15 ЛР3) */
  uint32_t cycles;         /* тривалість захоплення, такти DWT */
  uint16_t width;          /* K04: розміри кадру в буфері (з пропуском — половина, округлена вгору); 0 — кадру немає */
  uint16_t height;
  uint16_t late_lines;     /* K04: ліній, на початок яких захоплення прийшло пізно (HREF уже 1) */
} platform_cam_result_t;

/* K04: 1 — зараз читаються лінії кадру (від знайденого VSYNC до кінця). Для драйверів Platform,
 * що на мілісекунди зупиняють планувальник (DHT11): вони чекають кінця вікна. */
int Platform_CameraWindowActive(void);

platform_cam_status_t Platform_CameraCapture(const platform_cam_cfg_t *cfg, uint8_t *buf,
                                             size_t cap, platform_cam_result_t *res);

/* ЛР5 (K05): той самий кадр по кроках — для AO Camera, яка не може тримати процесор цілий кадр.
 * Platform_CameraCapture() — цикл саме з цих кроків, тож алгоритм один.
 *
 *   Platform_CameraStart(&c, cfg, buf, cap)   перевірка аргументів, без очікування;
 *   Platform_CameraSearch(&c)                  ОДНЕ читання VSYNC: 0 — шукати далі (наступний виклик
 *                                              через тік), 1 — кадр почався (вікно відкрите), −1 — помилка;
 *   Platform_CameraLine(&c, &next_us)          одна лінія датчика: чекає HREF, читає лінію під маскою;
 *                                              next_us — як в on_line_end; кадр закінчився —
 *                                              Platform_CameraMoreLines() == 0;
 *   Platform_CameraFinish(&c, &res)            результат і статус, закриває вікно (парний до Search == 1).
 *
 * Пошук VSYNC по одному читанню за виклик точний до інтервалу між викликами: імпульс VSYNC
 * (3 лінії VGA ≈ 6 мс) і завади коротші за vsync_min_us розрізняються, якщо викликати не рідше
 * ніж раз на 1 мс. Поля структури — внутрішні. */
typedef struct
{
  const platform_cam_cfg_t *cfg;
  uint8_t              *buf;
  platform_cam_result_t r;
  platform_cam_status_t st;
  uint32_t y;               /* наступна лінія датчика */
  uint32_t step;            /* 1 — кожна лінія, 2 — skip */
  uint32_t line_bytes;
  uint32_t out_line_bytes;
  uint32_t vsync_cyc;
  uint32_t href_cyc;
  uint32_t min_cyc;
  uint32_t t0;              /* початок (Start) */
  uint32_t t_phase;         /* початок поточного очікування VSYNC */
  uint32_t t_rise;          /* фронт імпульсу VSYNC */
  uint32_t rise_prev;       /* фронт HREF попередньої вчасної лінії */
  uint32_t period_cyc;      /* виміряний крок ліній; 0 — ще немає */
  uint8_t  phase;
  uint8_t  have_prev;
  uint8_t  started;         /* вікно відкрите (Search повернула 1) */
} platform_cam_capture_t;

#define PLATFORM_CAM_LINE_ERR      0   /* помилка — c.st */
#define PLATFORM_CAM_LINE_READ     1   /* лінію прочитано в буфер */
#define PLATFORM_CAM_LINE_SKIPPED  2   /* лінію пропущено (skip) — дочекались її кінця */

platform_cam_status_t Platform_CameraStart(platform_cam_capture_t *c, const platform_cam_cfg_t *cfg,
                                           uint8_t *buf, size_t cap);
int                   Platform_CameraSearch(platform_cam_capture_t *c);
int                   Platform_CameraLine(platform_cam_capture_t *c, uint32_t *next_line_us);
int                   Platform_CameraMoreLines(const platform_cam_capture_t *c);
platform_cam_status_t Platform_CameraFinish(platform_cam_capture_t *c, platform_cam_result_t *res);

#endif /* PLATFORM_H */
