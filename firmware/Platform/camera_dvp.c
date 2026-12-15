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

#ifdef PLATFORM_DVP_FAKE
#include "fake_dvp_port.h"
#else
#include "camera_dvp_port.h"
#endif

static uint32_t us_to_cycles(uint32_t us)
{
  return (uint32_t)(((uint64_t)us * Platform_CpuHz()) / 1000000U);
}

static int wait_vsync(uint32_t level, uint32_t timeout_cyc)
{
  uint32_t t0 = Platform_Cycles();

  while (DVP_VSYNC(dvp_read()) != level)
  {
    if ((uint32_t)(Platform_Cycles() - t0) >= timeout_cyc)
    {
      return 0;
    }
  }
  return 1;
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
 * Раніше фронт чекали з увімкненими перериваннями і маскували вже після нього. Переривання, що
 * припадає саме на фронт HREF (SysTick із тіком QP, EXTI кнопок / PIR з подією до AO, USART),
 * затримувало виявлення фронту на свою тривалість: перші байти лінії минали непрочитаними, а лінія
 * не позначалась late (на вході HREF ще був 0) — лише short. Ймовірність ∝ тривалість ISR × їх
 * частота × 120 ліній, тож вона зросла разом із роботою в перериваннях в ЛР5.
 *
 * Тепер: до передбаченого фронту (фронт попередньої лінії + виміряний крок) — без маски; за
 * LINE_GUARD_US до нього маска вмикається, і фронт ловиться вже без переривань. Якщо на момент
 * маски HREF уже 1 — лінія late (видно в DIAG capgate), а не тиха short. Передбачення немає
 * (перші дві лінії кадру, після пізньої) — як раніше. Фронт не прийшов за LINE_MASK_WAIT_US під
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

/* Початок кадру: VSYNC 0 → 1 → 0, причому імпульс 1 має тривати не менше
 * min_cyc. Коротший імпульс — завада на лінії (на стенді лічильник VSYNC
 * бачив до 4092 «кадрів»/с під час роботи руками біля плати, лог 15 ЛР3):
 * без фільтра захоплення почалось би посеред кадру і зшило б два кадри.
 * Загальна межа — 3 × timeout, щоб безперервні завади не тримали цикл вічно. */
static int wait_frame_start(uint32_t min_cyc, uint32_t timeout_cyc, uint16_t *glitches)
{
  uint32_t t0 = Platform_Cycles();
  uint64_t limit = (uint64_t)timeout_cyc * 3U;

  if (!wait_vsync(0U, timeout_cyc))
  {
    return 0;
  }
  for (;;)
  {
    uint32_t t_rise;

    if (!wait_vsync(1U, timeout_cyc))
    {
      return 0;
    }
    t_rise = Platform_Cycles();
    if (!wait_vsync(0U, timeout_cyc))
    {
      return 0;
    }
    if ((uint32_t)(Platform_Cycles() - t_rise) >= min_cyc)
    {
      return 1;
    }
    if (*glitches != UINT16_MAX)
    {
      (*glitches)++;
    }
    if ((uint32_t)(Platform_Cycles() - t0) >= limit)
    {
      return 0;
    }
  }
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

platform_cam_status_t Platform_CameraCapture(const platform_cam_cfg_t *cfg, uint8_t *buf,
                                             size_t cap, platform_cam_result_t *res)
{
  platform_cam_result_t r = { 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
  platform_cam_status_t st = PLATFORM_CAM_OK;
  uint32_t line_bytes;
  uint32_t step;
  uint32_t out_line_bytes;
  uint32_t out_height;
  uint32_t vsync_cyc;
  uint32_t href_cyc;
  uint32_t t0;
  int started = 0;
  /* K04 (short_frame): крок ліній за DWT — щоб сказати App, скільки часу до наступної лінії */
  uint32_t cyc_per_us = Platform_CpuHz() / 1000000U;
  uint32_t rise_prev = 0U;      /* фронт HREF попередньої лінії */
  uint32_t period_cyc = 0U;     /* останній виміряний крок ліній; 0 — ще немає */
  int have_prev = 0;

  if (res != NULL)
  {
    *res = r;
  }
  if ((cfg == NULL) || (buf == NULL) || (cfg->width == 0U) || (cfg->height == 0U) ||
      (cfg->bytes_per_pixel == 0U) || (cfg->pclk_spin_max == 0U))
  {
    return PLATFORM_CAM_ERR_ARG;
  }
  line_bytes = (uint32_t)cfg->width * cfg->bytes_per_pixel;
  /* K04: режим пропуску — кожен 2-й піксель і кожна 2-га лінія; у буфері кадр зменшений */
  step = (cfg->skip != 0U) ? 2U : 1U;
  out_line_bytes = ((((uint32_t)cfg->width + step) - 1U) / step) * cfg->bytes_per_pixel;
  out_height = (((uint32_t)cfg->height + step) - 1U) / step;
  if (cap < (size_t)out_line_bytes * out_height)
  {
    return PLATFORM_CAM_ERR_OVERFLOW;
  }
  r.width  = (uint16_t)(out_line_bytes / cfg->bytes_per_pixel);
  r.height = (uint16_t)out_height;

  vsync_cyc = us_to_cycles(cfg->vsync_timeout_us);
  href_cyc  = us_to_cycles(cfg->href_timeout_us);
  t0 = Platform_Cycles();

  /* Початок кадру: якщо зайшли посеред імпульсу — дочекатись його кінця,
   * потім наступного повноцінного імпульсу і його спаду. Тут чекаємо до одного кадру. */
  if (!wait_frame_start(us_to_cycles(cfg->vsync_min_us), vsync_cyc, &r.vsync_glitches))
  {
    st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  }
  else
  {
    /* K04: кадр знайдено — лише тепер App відкриває вікно зйомки (прапорець, пріоритет).
     * Пошук VSYNC (до 3 × vsync_timeout_us, нічого не маскується) у вікно не входить. */
    started = 1;
    s_window = 1U;
    if (cfg->on_frame_start != NULL)
    {
      cfg->on_frame_start();
    }
  }

  for (uint32_t y = 0U; (y < cfg->height) && (st == PLATFORM_CAM_OK); y++)
  {
    uint8_t *p = buf + (size_t)(y / step) * out_line_bytes;
    uint32_t primask = 0U;
    uint32_t i;
    uint32_t stored;
    uint32_t rise;
    int late = 0;

    /* K04: пропущена лінія (непарна при skip) — лише чекаємо її кінець, БЕЗ маскування
     * переривань і без читання даних: маскований час кадру вдвічі менший */
    if ((step != 1U) && ((y % step) != 0U))
    {
      if (!wait_line_start(href_cyc, &late))
      {
        st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
        continue;
      }
      rise = Platform_Cycles();
      if (late == 0)
      {
        if (have_prev != 0)
        {
          period_cyc = rise - rise_prev;
        }
        rise_prev = rise;
        have_prev = 1;
      }
      else
      {
        have_prev = 0;
      }
      if (!wait_href_low(href_cyc))
      {
        st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
      }
      continue;
    }

    /* Гасіння між лініями — з увімкненими перериваннями: SysTick не губиться. Сам фронт HREF —
     * під маскою (wait_line_start_locked) */
    if (cfg->irq_lock_per_line != 0U)
    {
      if (!wait_line_start_locked(href_cyc, &late, (have_prev != 0) && (period_cyc != 0U),
                                  rise_prev + period_cyc, &primask))
      {
        st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
        break;
      }
    }
    else if (!wait_line_start(href_cyc, &late))
    {
      st = PLATFORM_CAM_ERR_HREF_TIMEOUT;
      break;
    }
    /* Фронт HREF: крок ліній міряємо лише між двома вчасними фронтами сусідніх ліній. Пізній
     * прихід (late) — початок лінії вже втрачено, її час невідомий */
    rise = Platform_Cycles();
    if (late == 0)
    {
      if (have_prev != 0)
      {
        period_cyc = rise - rise_prev;
      }
      rise_prev = rise;
      have_prev = 1;
    }
    else
    {
      r.late_lines++;
      have_prev = 0;
    }

    if (step == 1U)
    {
      for (i = 0U; i < line_bytes; i++)
      {
        uint32_t w;

        if (!wait_pclk_rising(cfg->pclk_spin_max))
        {
          st = PLATFORM_CAM_ERR_PCLK_TIMEOUT;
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
      for (i = 0U; i < line_bytes; i++)
      {
        uint32_t w;

        if (!wait_pclk_rising(cfg->pclk_spin_max))
        {
          st = PLATFORM_CAM_ERR_PCLK_TIMEOUT;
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

    if (st == PLATFORM_CAM_OK)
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

    r.bytes += stored;
    r.lines++;
    if (i < line_bytes)
    {
      r.short_lines++;   /* за прочитаними з датчика байтами, а не за збереженими */
    }
    if ((st == PLATFORM_CAM_OK) && (cfg->on_line_end != NULL))
    {
      /* Скільки мкс до фронту наступної лінії (пропущеної теж): фронт цієї + крок − зараз.
       * 0 — оцінки немає (перша лінія, щойно пізній прихід, крок поза межами) */
      uint32_t next_us = 0U;

      if ((have_prev != 0) && (period_cyc != 0U) && (cyc_per_us != 0U))
      {
        uint32_t period_us = period_cyc / cyc_per_us;
        int32_t  left = (int32_t)((rise_prev + period_cyc) - Platform_Cycles());

        if ((period_us >= LINE_PERIOD_MIN_US) && (period_us <= LINE_PERIOD_MAX_US) && (left > 0))
        {
          next_us = (uint32_t)left / cyc_per_us;
        }
      }
      cfg->on_line_end(next_us);   /* початок проміжку між лініями: переривання вже розмасковано */
    }
  }

  if ((st == PLATFORM_CAM_OK) && (r.short_lines != 0U))
  {
    st = PLATFORM_CAM_ERR_SHORT_FRAME;
  }
  r.cycles = Platform_Cycles() - t0;
  s_window = 0U;
  if ((started != 0) && (cfg->on_frame_end != NULL))
  {
    cfg->on_frame_end();
  }
  if (res != NULL)
  {
    *res = r;
  }
  return st;
}
