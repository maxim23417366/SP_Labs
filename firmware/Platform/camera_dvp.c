/**
  ******************************************************************************
  * @file    camera_dvp.c
  * @brief   ЛР3 (I07): програмне захоплення одного кадру OV7670 через DVP GPIO.
  *
  *          STM32F411 не має DCMI, тому кожен байт читається процесором за
  *          наростаючим фронтом PCLK. Процесор зайнятий увесь кадр (плюс
  *          очікування його початку) — у Super Loop це найдовша блокувальна
  *          операція, яку вимірюють S3 і H14 (docs/camera.md).
  *
  *          Припущення про сигнали (за datasheet OV7670, «Horizontal Timing» /
  *          «VGA Frame Timing»; підтверджуються записом PulseView у H14):
  *            - VSYNC — імпульс активного рівня 1 на початку кадру (COM10[1] = 0);
  *            - HREF  = 1 на час валідних байтів лінії;
  *            - дані стабільні на наростаючому фронті PCLK (COM10[4] = 0);
  *            - PCLK тактує і в гасінні (COM10[5] = 0), тож «мертвий» PCLK —
  *              це несправність, а не пауза.
  ******************************************************************************
  */
#include "platform.h"

#include <string.h>

#ifdef PLATFORM_DVP_FAKE
#include "fake_dvp_port.h"
#else
#include "camera_dvp_port.h"
#endif

static uint32_t us_to_cycles(uint32_t us)
{
  return (uint32_t)(((uint64_t)us * Platform_CpuHz()) / 1000000U);
}

static int wait_href_high(uint32_t timeout_cyc)
{
  uint32_t t0 = Platform_Cycles();

  while (DVP_HREF(dvp_read()) == 0U)
  {
    if ((uint32_t)(Platform_Cycles() - t0) >= timeout_cyc)
    {
      return 0;
    }
  }
  return 1;
}

/* K04 (виправлення short_frame): початок лінії. На відміну від wait_href_high, помічає, що
 * HREF уже був 1 при першому ж читанні: ми прийшли посеред лінії (задача повернулась із
 * проміжку пізно), і її початок втрачено — *late = 1. */
static int wait_line_start(uint32_t timeout_cyc, int *late)
{
  *late = (DVP_HREF(dvp_read()) != 0U) ? 1 : 0;
  return (*late != 0) ? 1 : wait_href_high(timeout_cyc);
}

/* Вікно зйомки (від знайденого VSYNC до кінця кадру) — для Platform_CameraWindowActive() */
static volatile uint8_t s_window;

int Platform_CameraWindowActive(void)
{
  return (s_window != 0U) ? 1 : 0;
}

/* Межі правдоподібного кроку ліній для оцінки «до наступної лінії», мкс. Поза ними оцінка 0. */
#define LINE_PERIOD_MIN_US   500U
#define LINE_PERIOD_MAX_US   50000U

/* Фронт HREF лінії, яку читаємо, — під маскою переривань (виправлення short_frame, ЛР5 K04).
 *
 * Переривання, що припадає саме на фронт HREF (SysTick із тіком QP, EXTI кнопок / PIR з подією до
 * AO, USART), затримувало б виявлення фронту на свою тривалість: перші байти лінії минали б
 * непрочитаними, а лінія не позначалась late (на вході HREF ще 0) — лише short. Тому до
 * передбаченого фронту (фронт попередньої лінії + виміряний крок) — без маски; за LINE_GUARD_US до
 * нього маска вмикається, і фронт ловиться вже без переривань. HREF уже 1 — лінія late. Передбачення
 * немає (перші дві лінії кадру, після пізньої) — як раніше. Фронт не прийшов за LINE_MASK_WAIT_US під
 * маскою (крок змінився) — маска знімається, далі як раніше. */
#define LINE_GUARD_US      100U
#define LINE_MASK_WAIT_US  1000U

static int wait_line_start_locked(uint32_t timeout_cyc, int *late, int have_pred, uint32_t predicted,
                                  uint32_t *primask)
{
  uint32_t const t0 = Platform_Cycles();
  int ok;

  if (have_pred != 0)
  {
    uint32_t const guard = us_to_cycles(LINE_GUARD_US);
    uint32_t const lim = us_to_cycles(LINE_MASK_WAIT_US);
    uint32_t tm;

    /* Без маски — до передбаченого фронту − guard. HREF уже 1 — початок лінії пропущено (late) */
    *late = 0;
    for (;;)
    {
      if (DVP_HREF(dvp_read()) != 0U)
      {
        *late = 1;
        break;
      }
      if ((int32_t)((predicted - guard) - Platform_Cycles()) <= 0)
      {
        break;
      }
      if ((uint32_t)(Platform_Cycles() - t0) >= timeout_cyc)
      {
        return 0;
      }
    }
    *primask = dvp_irq_save();
    if (*late != 0)
    {
      return 1;
    }
    /* Під маскою: фронт ловиться без затримки від переривань */
    tm = Platform_Cycles();
    while (DVP_HREF(dvp_read()) == 0U)
    {
      if ((uint32_t)(Platform_Cycles() - tm) >= lim)
      {
        uint32_t const used = Platform_Cycles() - t0;

        dvp_irq_restore(*primask);
        ok = wait_line_start((used < timeout_cyc) ? (timeout_cyc - used) : 1U, late);
        if (ok != 0)
        {
          *primask = dvp_irq_save();
        }
        return ok;
      }
    }
    return 1;
  }
  ok = wait_line_start(timeout_cyc, late);
  if (ok != 0)
  {
    *primask = dvp_irq_save();
  }
  return ok;
}

/* K04: дочекатись спаду HREF (кінця лінії, яку пропускаємо). 0 — не спав за timeout_cyc. */
static int wait_href_low(uint32_t timeout_cyc)
{
  uint32_t t0 = Platform_Cycles();

  while (DVP_HREF(dvp_read()) != 0U)
  {
    if ((uint32_t)(Platform_Cycles() - t0) >= timeout_cyc)
    {
      return 0;
    }
  }
  return 1;
}

/* Свіжий наростаючий фронт PCLK. Лічильник ітерацій замість DWT — так
 * внутрішній цикл коротший і встигає за PCLK. 0 — PCLK не тактує. */
static inline int wait_pclk_rising(uint32_t spin)
{
  while (dvp_pclk() != 0U)
  {
    if (spin-- == 0U)
    {
      return 0;
    }
  }
  while (dvp_pclk() == 0U)
  {
    if (spin-- == 0U)
    {
      return 0;
    }
  }
  return 1;
}

/* ---- ЛР5 (K05): кадр по кроках -------------------------------------------------------- */

enum
{
  PH_WAIT_LOW = 0,   /* VSYNC має спершу бути 0: якщо зайшли посеред імпульсу — дочекатись кінця */
  PH_WAIT_HIGH,      /* фронт імпульсу */
  PH_PULSE,          /* імпульс триває: спад — початок кадру, якщо імпульс не коротший за min */
  PH_LINES,          /* кадр знайдено, читаються лінії */
  PH_DONE
};

platform_cam_status_t Platform_CameraStart(platform_cam_capture_t *c, const platform_cam_cfg_t *cfg,
                                           uint8_t *buf, size_t cap)
{
  uint32_t out_height;

  if (c == NULL)
  {
    return PLATFORM_CAM_ERR_ARG;
  }
  memset(c, 0, sizeof(*c));
  c->phase = PH_DONE;
  if ((cfg == NULL) || (buf == NULL) || (cfg->width == 0U) || (cfg->height == 0U) ||
      (cfg->bytes_per_pixel == 0U) || (cfg->pclk_spin_max == 0U))
  {
    c->st = PLATFORM_CAM_ERR_ARG;
    return c->st;
  }
  c->cfg = cfg;
  c->buf = buf;
  c->line_bytes = (uint32_t)cfg->width * cfg->bytes_per_pixel;
  /* K04: режим пропуску — кожен 2-й піксель і кожна 2-га лінія; у буфері кадр зменшений */
  c->step = (cfg->skip != 0U) ? 2U : 1U;
  c->out_line_bytes = ((((uint32_t)cfg->width + c->step) - 1U) / c->step) * cfg->bytes_per_pixel;
  out_height = (((uint32_t)cfg->height + c->step) - 1U) / c->step;
  if (cap < (size_t)c->out_line_bytes * out_height)
  {
    c->st = PLATFORM_CAM_ERR_OVERFLOW;
    return c->st;
  }
  c->r.width  = (uint16_t)(c->out_line_bytes / cfg->bytes_per_pixel);
  c->r.height = (uint16_t)out_height;
  c->vsync_cyc = us_to_cycles(cfg->vsync_timeout_us);
  c->href_cyc  = us_to_cycles(cfg->href_timeout_us);
  c->min_cyc   = us_to_cycles(cfg->vsync_min_us);
  c->t0 = Platform_Cycles();
  c->t_phase = c->t0;
  c->st = PLATFORM_CAM_OK;
  c->phase = PH_WAIT_LOW;
  return c->st;
}

static int search_fail(platform_cam_capture_t *c)
{
  c->st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  c->phase = PH_DONE;
  return -1;
}

/* Початок кадру: VSYNC 0 → 1 → 0, причому імпульс 1 має тривати не менше min. Коротший
 * імпульс — завада на лінії (на стенді лічильник VSYNC бачив до 4092 «кадрів»/с під час роботи
 * руками біля плати, лог 15 ЛР3): без фільтра захоплення почалось би посеред кадру і зшило б два
 * кадри. Кожне очікування — не довше за vsync_timeout_us, усе разом із завадами — 3 × timeout. */
int Platform_CameraSearch(platform_cam_capture_t *c)
{
  uint32_t v;
  uint32_t now;

  if ((c == NULL) || (c->st != PLATFORM_CAM_OK) || (c->phase > PH_PULSE))
  {
    return (c != NULL) && (c->phase == PH_LINES) ? 1 : -1;
  }
  v = DVP_VSYNC(dvp_read());
  now = Platform_Cycles();
  switch (c->phase)
  {
    case PH_WAIT_LOW:
      if (v == 0U)
      {
        c->phase = PH_WAIT_HIGH;
        c->t_phase = now;
        return 0;
      }
      break;

    case PH_WAIT_HIGH:
      if (v != 0U)
      {
        c->phase = PH_PULSE;
        c->t_rise = now;
        c->t_phase = now;
        return 0;
      }
      break;

    default:   /* PH_PULSE */
      if (v == 0U)
      {
        if ((uint32_t)(now - c->t_rise) >= c->min_cyc)
        {
          /* K04: кадр знайдено — лише тепер вікно зйомки. Пошук VSYNC у вікно не входить */
          c->phase = PH_LINES;
          c->started = 1U;
          s_window = 1U;
          return 1;
        }
        if (c->r.vsync_glitches != UINT16_MAX)
        {
          c->r.vsync_glitches++;
        }
        if ((uint64_t)(uint32_t)(now - c->t0) >= ((uint64_t)c->vsync_cyc * 3U))
        {
          return search_fail(c);
        }
        c->phase = PH_WAIT_HIGH;
        c->t_phase = now;
        return 0;
      }
      break;
  }
  if ((uint32_t)(now - c->t_phase) >= c->vsync_cyc)
  {
    return search_fail(c);
  }
  return 0;
}

int Platform_CameraMoreLines(const platform_cam_capture_t *c)
{
  return ((c != NULL) && (c->phase == PH_LINES) && (c->st == PLATFORM_CAM_OK) &&
          (c->y < c->cfg->height)) ? 1 : 0;
}

/* Фронт HREF: крок ліній міряємо лише між двома вчасними фронтами сусідніх ліній. Пізній прихід
 * (late) — початок лінії вже втрачено, її час невідомий */
static void note_rise(platform_cam_capture_t *c, uint32_t rise, int late)
{
  if (late == 0)
  {
    if (c->have_prev != 0U)
    {
      c->period_cyc = rise - c->rise_prev;
    }
    c->rise_prev = rise;
    c->have_prev = 1U;
  }
  else
  {
    c->have_prev = 0U;
  }
}

/* Скільки мкс до фронту наступної лінії: фронт цієї + крок − зараз. 0 — оцінки немає (перша
 * лінія, щойно пізній прихід, крок поза межами) */
static uint32_t next_line_us(const platform_cam_capture_t *c)
{
  uint32_t cyc_per_us = Platform_CpuHz() / 1000000U;

  if ((c->have_prev != 0U) && (c->period_cyc != 0U) && (cyc_per_us != 0U))
  {
    uint32_t period_us = c->period_cyc / cyc_per_us;
    int32_t  left = (int32_t)((c->rise_prev + c->period_cyc) - Platform_Cycles());

    if ((period_us >= LINE_PERIOD_MIN_US) && (period_us <= LINE_PERIOD_MAX_US) && (left > 0))
    {
      return (uint32_t)left / cyc_per_us;
    }
  }
  return 0U;
}

int Platform_CameraLine(platform_cam_capture_t *c, uint32_t *next_us)
{
  const platform_cam_cfg_t *cfg;
  uint8_t *p;
  uint32_t primask = 0U;
  uint32_t i;
  uint32_t stored;
  int late = 0;

  if (next_us != NULL)
  {
    *next_us = 0U;
  }
  if (!Platform_CameraMoreLines(c))
  {
    return PLATFORM_CAM_LINE_ERR;
  }
  cfg = c->cfg;
  p = c->buf + (size_t)(c->y / c->step) * c->out_line_bytes;

  /* K04: пропущена лінія (непарна при skip) — лише чекаємо її кінець, БЕЗ маскування
   * переривань і без читання даних: маскований час кадру вдвічі менший */
  if ((c->step != 1U) && ((c->y % c->step) != 0U))
  {
    c->y++;
    if (!wait_line_start(c->href_cyc, &late))
    {
      c->st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
      return PLATFORM_CAM_LINE_ERR;
    }
    note_rise(c, Platform_Cycles(), late);
    if (!wait_href_low(c->href_cyc))
    {
      c->st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
      return PLATFORM_CAM_LINE_ERR;
    }
    if (next_us != NULL)
    {
      *next_us = next_line_us(c);
    }
    return PLATFORM_CAM_LINE_SKIPPED;
  }

  c->y++;
  /* Гасіння між лініями — з увімкненими перериваннями: SysTick не губиться. Сам фронт HREF —
   * під маскою (wait_line_start_locked) */
  if (cfg->irq_lock_per_line != 0U)
  {
    if (!wait_line_start_locked(c->href_cyc, &late, (c->have_prev != 0U) && (c->period_cyc != 0U),
                                c->rise_prev + c->period_cyc, &primask))
    {
      c->st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
      return PLATFORM_CAM_LINE_ERR;
    }
  }
  else if (!wait_line_start(c->href_cyc, &late))
  {
    c->st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
    return PLATFORM_CAM_LINE_ERR;
  }
  note_rise(c, Platform_Cycles(), late);
  if (late != 0)
  {
    c->r.late_lines++;
  }

  if (c->step == 1U)
  {
    for (i = 0U; i < c->line_bytes; i++)
    {
      uint32_t w;

      if (!wait_pclk_rising(cfg->pclk_spin_max))
      {
        c->st = PLATFORM_CAM_ERR_PCLK_TIMEOUT;
        break;
      }
      w = dvp_read();
      if (DVP_HREF(w) == 0U)
      {
        break;   /* лінія закінчилась раніше: кадр іншого розміру, ніж налаштовано */
      }
      p[i] = DVP_DATA(w);
    }
    stored = i;
  }
  else
  {
    /* Кожен байт пікселя читається за своїм фронтом PCLK, але записується лише парний піксель
     * (0, 2, 4, …): bpp байтів зберігаємо, наступні bpp пропускаємо */
    uint32_t in_px = 0U;     /* байт усередині пікселя */
    uint32_t keep = 1U;      /* 1 — цей піксель зберігаємо */

    stored = 0U;
    for (i = 0U; i < c->line_bytes; i++)
    {
      uint32_t w;

      if (!wait_pclk_rising(cfg->pclk_spin_max))
      {
        c->st = PLATFORM_CAM_ERR_PCLK_TIMEOUT;
        break;
      }
      w = dvp_read();
      if (DVP_HREF(w) == 0U)
      {
        break;
      }
      if (keep != 0U)
      {
        p[stored++] = DVP_DATA(w);
      }
      if (++in_px == cfg->bytes_per_pixel)
      {
        in_px = 0U;
        keep ^= 1U;
      }
    }
  }

  if (c->st == PLATFORM_CAM_OK)
  {
    /* Решту лінії (якщо вона довша) пропускаємо: чекаємо спаду HREF */
    uint32_t spin = cfg->pclk_spin_max;
    while ((DVP_HREF(dvp_read()) != 0U) && (spin-- != 0U))
    {
    }
  }
  if (cfg->irq_lock_per_line != 0U)
  {
    dvp_irq_restore(primask);
  }

  c->r.bytes += stored;
  c->r.lines++;
  if (i < c->line_bytes)
  {
    c->r.short_lines++;   /* за прочитаними з датчика байтами, а не за збереженими */
  }
  if (c->st != PLATFORM_CAM_OK)
  {
    return PLATFORM_CAM_LINE_ERR;
  }
  if (next_us != NULL)
  {
    *next_us = next_line_us(c);
  }
  return PLATFORM_CAM_LINE_READ;
}

platform_cam_status_t Platform_CameraFinish(platform_cam_capture_t *c, platform_cam_result_t *res)
{
  platform_cam_status_t st;

  if (c == NULL)
  {
    return PLATFORM_CAM_ERR_ARG;
  }
  st = c->st;
  if ((st == PLATFORM_CAM_OK) && (c->phase != PH_LINES))
  {
    st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;   /* кадр так і не почався (пошук перервано) */
  }
  if ((st == PLATFORM_CAM_OK) && (c->r.short_lines != 0U))
  {
    st = PLATFORM_CAM_ERR_SHORT_FRAME;
  }
  c->st = st;
  c->r.cycles = Platform_Cycles() - c->t0;
  if (c->started != 0U)
  {
    s_window = 0U;
  }
  c->phase = PH_DONE;
  if (res != NULL)
  {
    *res = c->r;
  }
  return st;
}

/* Блокувальний кадр (ЛР3–ЛР4: CAM TEST у задачі, стенд) — ті самі кроки підряд */
platform_cam_status_t Platform_CameraCapture(const platform_cam_cfg_t *cfg, uint8_t *buf,
                                             size_t cap, platform_cam_result_t *res)
{
  platform_cam_capture_t c;
  platform_cam_status_t st;
  int found;

  if (res != NULL)
  {
    memset(res, 0, sizeof(*res));
  }
  st = Platform_CameraStart(&c, cfg, buf, cap);
  if (st != PLATFORM_CAM_OK)
  {
    return st;
  }
  do
  {
    found = Platform_CameraSearch(&c);
  } while (found == 0);
  if (found == 1)
  {
    if (cfg->on_frame_start != NULL)
    {
      cfg->on_frame_start();
    }
    while (Platform_CameraMoreLines(&c))
    {
      uint32_t next_us = 0U;

      if ((Platform_CameraLine(&c, &next_us) == PLATFORM_CAM_LINE_READ) && (cfg->on_line_end != NULL))
      {
        cfg->on_line_end(next_us);   /* початок проміжку між лініями: переривання вже розмасковано */
      }
    }
  }
  st = Platform_CameraFinish(&c, res);
  if ((found == 1) && (cfg->on_frame_end != NULL))
  {
    cfg->on_frame_end();
  }
  return st;
}
