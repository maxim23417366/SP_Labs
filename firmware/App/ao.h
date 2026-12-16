/**
  ******************************************************************************
  * @file    ao.h
  * @brief   ЛР5 (K02): спільні оголошення активних об'єктів QP/C — пріоритети, сигнали,
  *          часові інтервали, вказівники на AO. Схема — docs/qp-design.md.
  *
  *          Файли AO підключають лише цей заголовок і qpc.h: жодного API FreeRTOS
  *          (методичка ЛР5 §4.1, п. 9; перевіряє make ao-check).
  *          Новий сигнал додає автор AO у свою секцію переліку Signals; публіковані —
  *          лише перед MAX_PUB_SIG (розмір таблиці підписників).
  ******************************************************************************
  */
#ifndef AO_H
#define AO_H

#include "qpc.h"

#include <stdint.h>

/* ---- Пріоритети AO (docs/qp-design.md §2, §2.1): більше число — вищий ------------- */
/* У порті ports/freertos пріоритет задачі AO = пріоритет QP (FREERTOS_TASK_PRIO).
 * Пріоритети унікальні (Q_onError qf_qact 110 при повторі). */
enum AoPrio
{
    AO_PRIO_CAMERA   = 1U,
    AO_PRIO_ENV      = 2U,
    AO_PRIO_CONSOLE  = 3U,
    AO_PRIO_STORAGE  = 4U,
    AO_PRIO_FLASH    = 5U,
    AO_PRIO_LOCK     = 6U,
    AO_PRIO_SECURITY = 7U,
    AO_PRIO_I2CBUS   = 8U,
    AO_PRIO_BUTTONS  = 9U
};

/* Рівень FreeRTOS вікна зйомки (qp-design.md §6.1): вище за всі AO, жодному AO не належить */
#define AO_TASK_PRIO_CAPTURE  10U

/* ---- Сигнали (docs/qp-design.md §5.2) ----------------------------------------- */
enum Signals
{
    /* публіковані (QACTIVE_PUBLISH / QActive_subscribe) */
    CAPTURE_WIN_OPEN_SIG = Q_USER_SIG,   /* Camera → Env: почалося читання ліній */
    CAPTURE_WIN_CLOSE_SIG,               /* Camera → Env: вікно закрито */
    SERVO_MOVED_SIG,                     /* Lock → Security (K04): засувка рушила, геркону на час руху не вірити */
    MAX_PUB_SIG,

    /* пряме надсилання */
    /* AO-власники й Env (H02–H05); типи подій — ao/ao_events.h */
    BUS_REQ_SIG = MAX_PUB_SIG,          /* → I2cBus: BusReqEvt */
    BUS_DONE_SIG,                       /* I2cBus → клієнт: BusDoneEvt */
    BUS_RECOVER_SIG,                    /* часова: спроба відновити шину (fault) */

    FLASH_REQ_SIG,                      /* → Flash: FlashReqEvt */
    FLASH_DONE_SIG,                     /* Flash → клієнт: FlashDoneEvt */
    FLASH_RECOVER_SIG,                  /* часова: перевірка JEDEC ID (fault) */
    FLASH_POLL_SIG,                     /* часова клієнта Flash: повторити запит, поки BUSY */

    LOG_SIG,                            /* → Storage: LogEvt, запис журналу */
    LOG_ID_SIG,                         /* Storage → replyTo: LogIdEvt, номер запису */
    LOG_CMD_SIG,                        /* Console → Storage: LogCmdEvt */

    LOG_LINE_SIG,                       /* → Console: LogLineEvt, готовий рядок логу */
    LINE_SIG,                           /* ISR USART2 → Console: LineEvt */
    TX_SPACE_SIG,                       /* ISR USART2 → Console: у кільці TX є місце */
    LOG_POLL_SIG,                       /* часова Console: фонові рядки, страховка TX_SPACE і RX */
    CMD_DONE_SIG,                       /* Camera → Console: команду CAM … виконано */
    PRINT_SIG,                          /* Console → собі: наступний рядок виводу команди */

    ENV_TICK_SIG,                       /* часова Env: період вимірювання */
    ENV_STEP_SIG,                       /* часова Env: кінець старту DHT11 / перетворення BMP180 */
    ENV_PROBE_SIG,                      /* часова Env: чи з'явився BMP180 (fault) */

    /* Lock (K03); типи подій — ao/ao_lock.h. До K04 / K05 події шлють задачі ЛР4 через міст */
    LOCK_REQ_SIG,                       /* Buttons → Lock: B1, запит блокування (LockEvt) */
    CODE_OK_SIG,                        /* Buttons → Lock: правильний код */
    CODE_WRONG_SIG,                     /* Buttons → Lock: неправильний код */
    MOTION_SIG,                         /* Security → Lock: PIR */
    TAMPER_SIG,                         /* Security → Lock: удар MPU-6050 */
    DOOR_OPEN_SIG,                      /* Security → Lock: геркон, відчинено */
    DOOR_CLOSED_SIG,                    /* Security → Lock: геркон, зачинено */
    ENV_WARNING_SIG,                    /* Env → Lock: DHT11 тривало поза межами */
    CAPTURE_DONE_SIG,                   /* Camera → Lock: результат кадру (CaptureDoneEvt) */
    EXIT_TIMEOUT_SIG,                   /* часова Lock: кінець відліку 15 с (FR-03) */
    CAM_TIMEOUT_SIG,                    /* часова Lock: тайм-аут кадру 10 с / повтор запису результату */
    CTX_PING_SIG,                       /* Console → Lock: вимір перемикання (OSCOST CTX, лише SL_OS_COST) */

    /* Buttons і Security (K04) */
    BTN_EDGE_SIG,                       /* EXTI B1 / кнопок коду → Buttons: фронт (статична) */
    BTN_TIMEOUT_SIG,                    /* часова Buttons: дедлайн антидребезгу / тайм-аут коду */
    PIR_EDGE_SIG,                       /* EXTI PIR / MPU_INT → Security: фронт (статична) */
    SEC_TICK_SIG,                       /* часова Security: період 20 мс */

    /* Camera (K05) */
    CAPTURE_REQ_SIG,                    /* Lock → Camera: кадр для тривоги (CaptureReqEvt) */
    CANCEL_SIG,                         /* Lock → Camera: результату вже не чекають (CaptureReqEvt) */
    CAM_CMD_SIG,                        /* Console → Camera: команда CAM … (LineEvt) */
    CHUNK_SIG,                          /* Camera → собі: наступний крок кадру (статична) */
    LINE_DUE_SIG,                       /* часова Camera: скоро наступна лінія кадру */
    OP_TIMEOUT_SIG,                     /* часова Camera: операція триває задовго */
    CAM_WAIT_SIG,                       /* часова Camera: пауза після скидання OV7670, сходження AEC, повтор */

    /* Збірки сценаріїв QP (H06); у звичайній прошивці не надсилаються */
    QP_SAMPLE_TICK_SIG,                 /* часова Security (QP-33-lock-30ms): період SAMPLE 100 мс */
    QP_SAMPLE_SIG,                      /* Security → Lock (QP-33-lock-30ms): тестова подія з роботою в Lock */

    MAX_SIG
};

/* ---- Час: мілісекунди → тіки (тік FreeRTOS, методичка §7.4) -------------------- */
/* configTICK_RATE_HZ видно через qpc.h → qp_port.h → FreeRTOS.h; збірки сценаріїв H05/H06
 * перевизначають його з make, тож інтервали AO йдуть за тіком збірки. Округлення вгору:
 * при 200 Гц MS(1) = 1 тік = 5 мс (методичка §9.2). Хостові тести (tests/qp_host, без
 * FreeRTOS): 1 тік = 1 мс, як типова збірка. */
#ifdef configTICK_RATE_HZ
#define AO_TICKS_PER_SEC  ((uint32_t)configTICK_RATE_HZ)
#else
#define AO_TICKS_PER_SEC  1000U
#endif
#define MS(ms_)           ((uint32_t)((((uint32_t)(ms_)) * AO_TICKS_PER_SEC + 999U) / 1000U))

/* ---- Активні об'єкти ------------------------------------------------------------ */
extern QActive * const AO_I2cBus;
extern QActive * const AO_Flash;
extern QActive * const AO_Storage;
extern QActive * const AO_Console;
extern QActive * const AO_Env;
extern QActive * const AO_Lock;
extern QActive * const AO_Buttons;
extern QActive * const AO_Security;
extern QActive * const AO_Camera;

/* ---- Метрики QSTAT (I02, методичка §8.4) ------------------------------------------ */
/* AO з чергою відкладених подій (Storage; Console, якщо H04 обере defer) реєструє її один раз
 * після QEQueue_init() — рядок «DEFER <name> min_free=<deferQ.nMin>/<місткість>» у QSTAT.
 * Черги самих AO і пули реєструє bsp.c (BSP_traceAo / BSP_tracePool, Core/Inc/qp_metrics.h). */
void BSP_traceDefer(char const * const name, QEQueue const * const q);

#endif /* AO_H */
