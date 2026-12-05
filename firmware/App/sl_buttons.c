/**
  ******************************************************************************
  * @file    sl_buttons.c
  * @brief   ЛР3 (K03/K04), ЛР4 (K06): USER B1 і код з 4 кнопок (див. sl_buttons.h).
  *
  *          Сильна SmartLock_ButtonsPoll() не блокує: за один виклик забирає фронти
  *          кнопок коду з кільця платформи, проганяє антидребезг п'яти кнопок за
  *          часом, за потреби скидає прострочене введення і ставить події в
  *          чергу. Час — з параметра now_ms (різниці uint32 стійкі до
  *          переповнення) і з тактів DWT у мітках фронтів.
  *
  *          Антидребезг (issue #54): ISR рівень піна не читає, лише фіксує момент
  *          кожного фронту. Тут фронти складаються в серії: серія триває, поки
  *          проміжок між сусідніми фронтами менший за TBD_BTN_DEBOUNCE_MS. Коли
  *          після останнього фронту минуло TBD_BTN_DEBOUNCE_MS, рівень читається
  *          ОДИН раз: якщо він відрізняється від прийнятого стану — це натискання
  *          (мітка = перший фронт серії) або відпускання; якщо ні — завада. Дребезг
  *          і запізніла ISR після вікна маски лише відсувають читання, але не
  *          змінюють результат.
  *
  *          Переповнення кільця (K06, bench: key_lost=477 від завад сервопривода): ISR не
  *          губить фронти, а складає їх у запис «пачка» кнопки (Platform_TakeKeyBurst: від
  *          першого до останнього фронту). Тут пачка — така сама серія з прапорцем ovf
  *          (кількість фронтів невідома): та сама тиша TBD_BTN_DEBOUNCE_MS і одне читання
  *          рівня. Завада, після якої рівень «відпущено», цифри не дає; справжнє натискання
  *          з дребезгом на сотні фронтів розпізнається, бо рівень читається після тиші.
  ******************************************************************************
  */
#include "sl_buttons.h"

#include <stdbool.h>
#include <stdint.h>

#include "event_queue.h"
#include "evt.h"
#include "perf.h"
#include "platform.h"
#include "smartlock_hooks.h"

#define BTN_COUNT        5U   /* BTN1..BTN4 (індекси 0..3) + B1 (індекс 4) */
#define BTN_CODE_COUNT   4U
#define BTN_IDX_B1       4U

_Static_assert((TBD_CODE_LEN >= 1U) && (TBD_CODE_LEN <= 255U), "TBD_CODE_LEN: 1..255");

/* Код — у const-масиві (flash); розмір масиву перевіряється нижче */
static const uint8_t s_code[TBD_CODE_LEN] = TBD_CODE_VALUE;

_Static_assert(sizeof((const uint8_t[])TBD_CODE_VALUE) == TBD_CODE_LEN,
               "TBD_CODE_VALUE: кількість елементів має дорівнювати TBD_CODE_LEN");

/* Маски входів: BTN1..BTN4 дають символи 1..4, останній елемент — B1 */
static const uint32_t s_mask[BTN_COUNT] =
{
    PLATFORM_IN_BTN1, PLATFORM_IN_BTN2, PLATFORM_IN_BTN3, PLATFORM_IN_BTN4,
    PLATFORM_IN_LOCK
};

typedef struct
{
    bool     stable;      /* прийнятий (після тиші) стан: true = натиснуто */
    bool     raw;         /* рівень, прочитаний у попередньому проході (страховка) */
    bool     open;        /* є серія фронтів, яка ще не прочитана */
    bool     ovf;         /* у серії є пачка з переповнення: парність фронтів невідома */
    uint8_t  n;           /* фронтів у серії (насичується на 255) */
    uint32_t first_cyc;   /* такт DWT першого фронту серії */
    uint32_t first_ms;
    uint32_t last_cyc;    /* такт і мілісекунди останнього фронту серії */
    uint32_t last_ms;
} btn_t;

/* Прийняте натискання кнопки коду, яке ще не стало символом (акорд перевіряється
 * по всіх натисканнях одного проходу) */
typedef struct
{
    uint8_t  btn;
    uint32_t first_cyc;
    uint32_t sym_ms;      /* коли натискання стало стабільним: відлік тайм-ауту коду */
    bool     deferred;    /* серію закрито без читання рівня (цикл її не обслужив) */
} press_t;

#define PRESS_MAX   (PLATFORM_KEY_EDGE_QUEUE + BTN_COUNT)

static struct
{
    bool     started;
    bool     backlog;               /* кільце не вичерпано за прохід: пачки чекають наступного */
    btn_t    btn[BTN_COUNT];
    uint8_t  entry[TBD_CODE_LEN];   /* введені символи; стирається після оцінки */
    uint8_t  count;
    uint32_t last_ms;               /* час останнього прийнятого натискання коду */
    uint32_t dropped;
    uint32_t late;                  /* натискань, прийнятих із відкладених фронтів */
} s_b;

/* Статичний, не на стеку: резерв стека малий (docs/superloop.md §5) */
static press_t s_press[PRESS_MAX];
static unsigned s_npress;

void SmartLock_ButtonsInit(void)
{
    uint8_t i;

    s_b.started = false;
    s_b.backlog = false;
    for (i = 0U; i < BTN_COUNT; i++)
    {
        s_b.btn[i].stable = false;
        s_b.btn[i].raw = false;
        s_b.btn[i].open = false;
        s_b.btn[i].ovf = false;
        s_b.btn[i].n = 0U;
        s_b.btn[i].first_cyc = 0U;
        s_b.btn[i].first_ms = 0U;
        s_b.btn[i].last_cyc = 0U;
        s_b.btn[i].last_ms = 0U;
    }
    for (i = 0U; i < TBD_CODE_LEN; i++)
    {
        s_b.entry[i] = 0U;
    }
    s_b.count = 0U;
    s_b.last_ms = 0U;
    s_b.dropped = 0U;
    s_b.late = 0U;
    s_npress = 0U;
}

uint32_t SmartLock_ButtonsLate(void)
{
    return s_b.late;
}

uint32_t SmartLock_ButtonsDropped(void)
{
    return s_b.dropped;
}

unsigned SmartLock_ButtonsCodeProgress(void)
{
    return s_b.count;
}

/* Подія в чергу; повна черга — не губимо мовчки */
static void post(sl_event_type_t type, uint32_t arg)
{
    if (!SmartLock_PostEvent(type, arg))
    {
        s_b.dropped++;
    }
}

static bool is_pressed(uint32_t in, uint8_t i)
{
    return (in & s_mask[i]) == 0U;   /* pull-up: натиснуто = 0 */
}

static void clear_entry(void)
{
    uint8_t i;

    for (i = 0U; i < TBD_CODE_LEN; i++)
    {
        s_b.entry[i] = 0U;
    }
    s_b.count = 0U;
}

/* Оцінка повної послідовності: без раннього виходу, далі введення стирається */
static void evaluate(void)
{
    uint8_t diff = 0U;
    uint8_t i;

    for (i = 0U; i < TBD_CODE_LEN; i++)
    {
        diff |= (uint8_t)(s_b.entry[i] ^ s_code[i]);
    }
    post((diff == 0U) ? SL_EV_CODE_OK : SL_EV_CODE_WRONG, (uint32_t)TBD_CODE_LEN);
    clear_entry();
}

static void add_symbol(uint8_t symbol, uint32_t t_ms)
{
    s_b.entry[s_b.count] = symbol;
    s_b.count++;
    s_b.last_ms = t_ms;
    if (s_b.count >= TBD_CODE_LEN)
    {
        evaluate();
    }
}

/* a - b у мілісекундах зі знаком (різниця uint32 стійка до переповнення) */
static int32_t ms_diff(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b);
}

/* Проміжок між двома тактами DWT, мкс (не від'ємний: сусідні фронти йдуть за часом) */
static uint32_t cyc_gap_us(uint32_t later, uint32_t earlier)
{
    int32_t d = (int32_t)(later - earlier);

    return Platform_CyclesToUs((d > 0) ? (uint32_t)d : 0U);
}

static bool near_us(uint32_t a, uint32_t b)
{
    return ((cyc_gap_us(a, b) < (TBD_BTN_DEBOUNCE_MS * 1000U)) &&
            (cyc_gap_us(b, a) < (TBD_BTN_DEBOUNCE_MS * 1000U)));
}

/* ---- серії фронтів ----------------------------------------------------------------- */

static bool burst_due(const btn_t *b, uint32_t now_ms)
{
    return b->open && ((uint32_t)(now_ms - b->last_ms) >= TBD_BTN_DEBOUNCE_MS);
}

/* Дві кнопки коду, серії яких почались ближче за TBD_BTN_DEBOUNCE_MS, — можливий
 * акорд. Поки друга серія не дозріла, першу не вирішуємо: інакше кнопки, що
 * дозріли в різних проходах, пройшли б як два окремі натискання. */
static bool near_open_burst(uint8_t i, const btn_t *b, uint8_t j)
{
    return (j != i) && (j < BTN_CODE_COUNT) && (i < BTN_CODE_COUNT) &&
           s_b.btn[j].open && near_us(b->first_cyc, s_b.btn[j].first_cyc);
}

static bool burst_ready(uint8_t i, uint32_t now_ms)
{
    const btn_t *b = &s_b.btn[i];
    uint8_t      j;

    if (!burst_due(b, now_ms))
    {
        return false;
    }
    for (j = 0U; j < BTN_CODE_COUNT; j++)
    {
        if (near_open_burst(i, b, j) && !burst_due(&s_b.btn[j], now_ms))
        {
            return false;
        }
    }
    return true;
}

/* Стабільний стан кнопки i змінився на new_state; deferred — серію закрито без читання
 * рівня (цикл її не вирішив вчасно). Натискання кнопки коду — у s_press (мітка — перший
 * фронт серії), B1 — прапорець для події LOCK_REQUEST. */
static void transition(uint8_t i, bool new_state, bool deferred, uint32_t *b1_press)
{
    btn_t *b = &s_b.btn[i];

    b->stable = new_state;
    if (!new_state)
    {
        return;   /* відпускання — лише зміна стану */
    }
    if (i == BTN_IDX_B1)
    {
        *b1_press = 1U;
    }
    else if (s_npress < PRESS_MAX)
    {
        s_press[s_npress].btn = i;
        s_press[s_npress].first_cyc = b->first_cyc;
        s_press[s_npress].sym_ms = b->last_ms + TBD_BTN_DEBOUNCE_MS;
        s_press[s_npress].deferred = deferred;
        s_npress++;
    }
}

/* Фронт кнопки i у момент (cyc, ms). Якщо попередня серія вже мала б закінчитись
 * (тиша >= TBD_BTN_DEBOUNCE_MS), а цикл її не вирішив (стояв у зйомці), вона
 * закривається без читання за парністю фронтів: непарна кількість — зміна стану,
 * парна — глітч. Серія з пачкою переповнення (ovf) парності не має: стан вважається
 * незмінним, а рішення, що могло бути хибним, лічиться в key_lost. Рівень у проході, що їх забрав, читається лише для останньої серії.
 * true — стабільний стан змінився. */
static bool feed_edge(uint8_t i, uint32_t cyc, uint32_t ms, uint32_t *b1_press)
{
    btn_t *b = &s_b.btn[i];
    bool   changed = false;

    if (b->open && (cyc_gap_us(cyc, b->last_cyc) >= (TBD_BTN_DEBOUNCE_MS * 1000U)))
    {
        b->open = false;
        if (b->ovf)
        {
            Platform_KeyNoteLost();
        }
        else if ((b->n & 1U) != 0U)
        {
            transition(i, !b->stable, true, b1_press);
            changed = true;
        }
    }
    if (!b->open)
    {
        b->open = true;
        b->ovf = false;
        b->n = 0U;
        b->first_cyc = cyc;
        b->first_ms = ms;
    }
    if (b->n < 255U)
    {
        b->n++;
    }
    b->last_cyc = cyc;
    b->last_ms = ms;
    return changed;
}

/* Пачка фронтів з переповнення кільця: як серія з першого фронту до останнього. Рівня в ISR
 * немає, тож вирішить звичайна тиша і одне читання. true — стабільний стан змінився. */
static bool feed_burst(const platform_key_burst_t *k, uint32_t *b1_press)
{
    btn_t *b = &s_b.btn[k->btn];
    bool   changed = feed_edge(k->btn, k->first_cyc, k->first_ms, b1_press);

    b->ovf = true;
    b->last_cyc = k->last_cyc;
    b->last_ms = k->last_ms;
    return changed;
}

/* Сортування натискань за першим фронтом (вставкою: їх мало) */
static void sort_press(void)
{
    unsigned a;
    unsigned c;

    for (a = 1U; a < s_npress; a++)
    {
        press_t x = s_press[a];

        c = a;
        while ((c > 0U) && ((int32_t)(s_press[c - 1U].first_cyc - x.first_cyc) > 0))
        {
            s_press[c] = s_press[c - 1U];
            c--;
        }
        s_press[c] = x;
    }
}

static void add_pressed_symbol(const press_t *p)
{
    if ((s_b.count > 0U) && (ms_diff(p->sym_ms, s_b.last_ms) >= (int32_t)TBD_CODE_TIMEOUT_MS))
    {
        clear_entry();   /* пауза перед цим натисканням довша за тайм-аут */
    }
    Evt_LogAt(Perf_CyclesStampToUs64(p->first_cyc), "code_key_press", EVT_NOARG);
    Evt_Log("code_key_handled");
    if (p->deferred)
    {
        s_b.late++;
    }
    add_symbol((uint8_t)(p->btn + 1U), p->sym_ms);
}

/* Натискання, прийняті в цьому проході, за часом першого фронту. Дві і більше
 * кнопки з першими фронтами ближче за TBD_BTN_DEBOUNCE_MS (ланцюжком) — акорд:
 * усі відкидаються, введення не змінюється. Натискання «внахлест» (наступна
 * кнопка до відпускання попередньої, але пізніше за антидребезг) — не акорд. */
static bool flush_presses(void)
{
    unsigned a = 0U;
    unsigned c;
    bool     did = false;

    sort_press();
    while (a < s_npress)
    {
        c = a + 1U;
        while ((c < s_npress) && near_us(s_press[c].first_cyc, s_press[c - 1U].first_cyc))
        {
            c++;
        }
        if (c - a >= 2U)
        {
            Evt_LogArg("code_key_chord", (uint32_t)s_press[a].btn + 1U);
        }
        else
        {
            add_pressed_symbol(&s_press[a]);
            did = true;
        }
        a = c;
    }
    s_npress = 0U;
    return did;
}

/* Ледача ініціалізація: вихідні рівні вважаємо стабільними (затиснута кнопка
 * не дає події до відпускання) */
static void start(uint32_t in)
{
    uint8_t i;

    for (i = 0U; i < BTN_COUNT; i++)
    {
        bool p = is_pressed(in, i);

        s_b.btn[i].stable = p;
        s_b.btn[i].raw = p;
        s_b.btn[i].open = false;
    }
    while (Platform_TakeKeyEdge(NULL) != 0)
    {
        /* фронти до старту модуля — не код */
    }
    while (Platform_TakeKeyBurst(NULL) != 0)
    {
        /* і пачки теж */
    }
    s_b.started = true;
}

bool SmartLock_ButtonsPoll(uint32_t now_ms, bool b1_edge)
{
    uint32_t in = Platform_ReadInputs();
    bool     did = false;
    bool     seen[BTN_COUNT] = { false, false, false, false, false };
    uint32_t b1_press = 0U;
    platform_key_edge_t e;
    platform_key_burst_t k;
    unsigned n;
    uint8_t  i;

    if (!s_b.started)
    {
        start(in);
        return false;
    }

    /* 1. Фронти з кільця платформи (лише кнопки коду) і підказка про фронт B1. За
     * прохід — не більше ємності кільця: фронти, що прийшли за цей час, чекають
     * наступного проходу. */
    for (n = 0U; (n < PLATFORM_KEY_EDGE_QUEUE) && (Platform_TakeKeyEdge(&e) != 0); n++)
    {
        if (e.btn < BTN_CODE_COUNT)
        {
            did |= feed_edge(e.btn, e.t_cyc, e.t_ms, &b1_press);
            seen[e.btn] = true;
        }
    }
    /* Пачки з переповнення — лише коли кільце вичерпано: фронти в ньому старші за пачку.
     * Інакше — наступного проходу (backlog тримає NextDueMs на 1 мс). */
    s_b.backlog = (n >= PLATFORM_KEY_EDGE_QUEUE);
    while (!s_b.backlog && (Platform_TakeKeyBurst(&k) != 0))
    {
        if (k.btn < BTN_CODE_COUNT)
        {
            did |= feed_burst(&k, &b1_press);
            seen[k.btn] = true;
        }
    }
    if (b1_edge)
    {
        did |= feed_edge(BTN_IDX_B1, Platform_Cycles(), now_ms, &b1_press);
        seen[BTN_IDX_B1] = true;
    }

    /* 2. Страховка без фронтів (хост, Super Loop без EXTI, втрачений фронт): рівень
     * змінився відносно попереднього проходу — це фронт «зараз»; рівень, що не
     * збігається з прийнятим при закритій серії, відкриває серію сам. */
    for (i = 0U; i < BTN_COUNT; i++)
    {
        bool raw = is_pressed(in, i);

        if ((raw != s_b.btn[i].raw) && !seen[i])
        {
            did |= feed_edge(i, Platform_Cycles(), now_ms, &b1_press);
        }
        else if (!s_b.btn[i].open && (raw != s_b.btn[i].stable))
        {
            (void)feed_edge(i, Platform_Cycles(), now_ms, &b1_press);
        }
        s_b.btn[i].raw = raw;
    }

    /* 3. Серії, після яких була тиша TBD_BTN_DEBOUNCE_MS: один раз читаємо рівень */
    {
        bool ready[BTN_COUNT];

        for (i = 0U; i < BTN_COUNT; i++)
        {
            ready[i] = burst_ready(i, now_ms);
        }
        for (i = 0U; i < BTN_COUNT; i++)
        {
            if (ready[i])
            {
                bool lvl = is_pressed(in, i);

                s_b.btn[i].open = false;
                if (lvl != s_b.btn[i].stable)
                {
                    transition(i, lvl, false, &b1_press);
                    did = true;
                }
            }
        }
    }

    if (flush_presses())
    {
        did = true;
    }

    /* пауза між натисканнями: незавершене введення скидається без події */
    if ((s_b.count > 0U) && ((uint32_t)(now_ms - s_b.last_ms) >= TBD_CODE_TIMEOUT_MS))
    {
        clear_entry();
        did = true;
    }

    if (b1_press != 0U)
    {
        post(SL_EV_LOCK_REQUEST, now_ms);   /* контракт sl_fsm.h: мітка прийнятого B1 */
    }

    return did;
}

/* Скільки мс до моменту, коли пройшов би потрібний прохід (не менше 1) */
static uint32_t until_ms(uint32_t at_ms, uint32_t now_ms)
{
    int32_t d = ms_diff(at_ms, now_ms);

    return (d > 0) ? (uint32_t)d : 1U;
}

uint32_t SmartLock_ButtonsNextDueMs(uint32_t now_ms)
{
    uint32_t best = 0U;
    uint8_t  i;
    uint8_t  j;

    if (!s_b.started)
    {
        return 0U;
    }
    if (s_b.backlog)
    {
        return 1U;
    }
    for (i = 0U; i < BTN_COUNT; i++)
    {
        const btn_t *b = &s_b.btn[i];
        uint32_t     at;
        uint32_t     d;

        if (!b->open)
        {
            continue;
        }
        at = b->last_ms + TBD_BTN_DEBOUNCE_MS;
        for (j = 0U; j < BTN_CODE_COUNT; j++)
        {
            /* серія чекає ближчу за часом сусідню: її момент не раніший за сусідній */
            if (near_open_burst(i, b, j) && (ms_diff(s_b.btn[j].last_ms + TBD_BTN_DEBOUNCE_MS, at) > 0))
            {
                at = s_b.btn[j].last_ms + TBD_BTN_DEBOUNCE_MS;
            }
        }
        d = until_ms(at, now_ms);
        if ((best == 0U) || (d < best))
        {
            best = d;
        }
    }
    if (s_b.count > 0U)
    {
        uint32_t d = until_ms(s_b.last_ms + TBD_CODE_TIMEOUT_MS, now_ms);

        if ((best == 0U) || (d < best))
        {
            best = d;
        }
    }
    return best;
}
