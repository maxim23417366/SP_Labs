/**
  * @file    test_camera_dvp.c
  * @brief   Алгоритм захоплення кадру Platform/camera_dvp.c на ПК.
  *
  *          Справжній camera_dvp.c компілюється з -DPLATFORM_DVP_FAKE: замість
  *          GPIOC/GPIOA він читає модель сигналів fake_dvp.c (VSYNC, HREF, PCLK,
  *          D0..D7), а час — fake DWT. Так перевіряються синхронізація кадру,
  *          побайтна вибірка за фронтом PCLK, тайм-аути і маскування переривань
  *          на лінію — до того, як Колодницький перевірить сигнали на стенді (H14).
  */
#include <string.h>

#include "unity.h"
#include "fake_dvp.h"
#include "fake_platform.h"
#include "platform.h"

#define W     8U
#define H     5U
#define BPP   2U
#define LINE  (W * BPP)

static uint8_t buf[LINE * H + 16U];
static platform_cam_cfg_t cfg;

/* Блокувальний кадр — ті самі кроки підряд, які в прошивці виконує AO Camera
 * (Platform_CameraStart / Search / Line / Finish) */
static platform_cam_status_t Platform_CameraCapture(const platform_cam_cfg_t *c_cfg, uint8_t *c_buf,
                                                    size_t cap, platform_cam_result_t *res)
{
  platform_cam_capture_t c;
  platform_cam_status_t st;
  int found;

  if (res != NULL)
  {
    memset(res, 0, sizeof(*res));
  }
  st = Platform_CameraStart(&c, c_cfg, c_buf, cap);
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
    if (c_cfg->on_frame_start != NULL)
    {
      c_cfg->on_frame_start();
    }
    while (Platform_CameraMoreLines(&c))
    {
      uint32_t next_us = 0U;

      if ((Platform_CameraLine(&c, &next_us) == PLATFORM_CAM_LINE_READ) && (c_cfg->on_line_end != NULL))
      {
        c_cfg->on_line_end(next_us);
      }
    }
  }
  st = Platform_CameraFinish(&c, res);
  if ((found == 1) && (c_cfg->on_frame_end != NULL))
  {
    c_cfg->on_frame_end();
  }
  return st;
}

void setUp(void)
{
  fake_platform_reset();
  fake_platform.cpu_hz = 96000000U;   /* SYSCLK стенда: us_to_cycles() як на платі */
  fake_dvp_reset(LINE, H);
  memset(buf, 0xA5, sizeof(buf));
  cfg.width = W;
  cfg.height = H;
  cfg.bytes_per_pixel = BPP;
  cfg.irq_lock_per_line = 1U;
  cfg.skip = 0U;
  cfg.on_frame_start = NULL;
  cfg.on_line_end = NULL;
  cfg.on_frame_end = NULL;
  cfg.vsync_timeout_us = 1000U;   /* 96 000 тактів = 9 600 кроків моделі */
  cfg.vsync_min_us = 1U;          /* 96 тактів < 200 тактів справжнього імпульсу моделі */
  cfg.href_timeout_us = 200U;
  cfg.pclk_spin_max = 200U;
}

void tearDown(void)
{
}

static void assert_frame_ok(void)
{
  for (uint32_t y = 0U; y < H; y++)
  {
    for (uint32_t x = 0U; x < LINE; x++)
    {
      TEST_ASSERT_EQUAL_HEX8_MESSAGE(fake_dvp_byte(y, x), buf[y * LINE + x], "pixel byte");
    }
  }
  TEST_ASSERT_EQUAL_HEX8(0xA5U, buf[LINE * H]);   /* за межі кадру не писали */
}

static void test_full_frame_bytes_match(void)
{
  platform_cam_result_t r;

  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT32(LINE * H, r.bytes);
  TEST_ASSERT_EQUAL_UINT16(H, r.lines);
  TEST_ASSERT_EQUAL_UINT16(0U, r.short_lines);
  TEST_ASSERT_TRUE(r.cycles > 0U);
  /* переривання маскуються рівно на кожну лінію і завжди відновлюються */
  TEST_ASSERT_EQUAL_UINT32(H, fake_dvp.irq_saves);
  TEST_ASSERT_EQUAL_UINT32(H, fake_dvp.irq_restores);
  TEST_ASSERT_EQUAL_UINT32(1U, fake_dvp.irq_depth_max);
}

/* ---- K04: режим пропуску — кожен 2-й піксель і кожна 2-га лінія ------------------------- */

#define SKIP_W   ((W + 1U) / 2U)     /* 4 */
#define SKIP_H   ((H + 1U) / 2U)     /* 3 */

static void assert_skip_frame_ok(void)
{
  for (uint32_t oy = 0U; oy < SKIP_H; oy++)
  {
    for (uint32_t ox = 0U; ox < SKIP_W; ox++)
    {
      for (uint32_t b = 0U; b < BPP; b++)
      {
        /* вихідний піксель (ox, oy) — піксель (2·ox, 2·oy) джерела, байт b */
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(fake_dvp_byte(2U * oy, (2U * ox * BPP) + b),
                                       buf[(((oy * SKIP_W) + ox) * BPP) + b], "skipped pixel byte");
      }
    }
  }
  TEST_ASSERT_EQUAL_HEX8(0xA5U, buf[SKIP_W * SKIP_H * BPP]);   /* за межі зменшеного кадру не писали */
}

static void test_skip_reads_every_second_pixel_and_line(void)
{
  platform_cam_result_t r;

  cfg.skip = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_skip_frame_ok();
  TEST_ASSERT_EQUAL_UINT16(SKIP_W, r.width);
  TEST_ASSERT_EQUAL_UINT16(SKIP_H, r.height);
  TEST_ASSERT_EQUAL_UINT32(SKIP_W * SKIP_H * BPP, r.bytes);
  TEST_ASSERT_EQUAL_UINT16(SKIP_H, r.lines);
  TEST_ASSERT_EQUAL_UINT16(0U, r.short_lines);
  /* маскуються лише лінії, які читаються: 3 із 5; пропущені — з увімкненими перериваннями */
  TEST_ASSERT_EQUAL_UINT32(SKIP_H, fake_dvp.irq_saves);
  TEST_ASSERT_EQUAL_UINT32(SKIP_H, fake_dvp.irq_restores);
  TEST_ASSERT_EQUAL_UINT32(1U, fake_dvp.irq_depth_max);
}

static void test_skip_works_from_mid_frame_and_with_wider_camera_lines(void)
{
  platform_cam_result_t r;

  cfg.skip = 1U;
  fake_dvp.start_step = 200U;
  fake_dvp.extra_bytes = 6U;      /* камера дає ширший кадр: зайве відкидається, як і без пропуску */
  fake_dvp.half_period = 3U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_skip_frame_ok();
}

static void test_default_mode_reports_full_geometry_and_is_unchanged(void)
{
  platform_cam_result_t r;

  cfg.skip = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT16(W, r.width);
  TEST_ASSERT_EQUAL_UINT16(H, r.height);
  TEST_ASSERT_EQUAL_UINT32(H, fake_dvp.irq_saves);
}

static void test_skip_short_line_counts_by_source_bytes(void)
{
  platform_cam_result_t r;

  cfg.skip = 1U;
  fake_dvp.short_line = 2;        /* лінія 2 читається (парна): на 3 байти коротша за джерело */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_SHORT_FRAME, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(1U, r.short_lines);
  TEST_ASSERT_EQUAL_UINT16(SKIP_H, r.lines);

  setUp();
  cfg.skip = 1U;
  fake_dvp.short_line = 1;        /* лінія 1 пропускається: її довжина не перевіряється */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(0U, r.short_lines);
}

static void test_skip_buffer_needs_only_the_reduced_frame(void)
{
  platform_cam_result_t r;

  cfg.skip = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_OVERFLOW, Platform_CameraCapture(&cfg, buf, (SKIP_W * SKIP_H * BPP) - 1U, &r));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, SKIP_W * SKIP_H * BPP, &r));
  cfg.skip = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_OVERFLOW, Platform_CameraCapture(&cfg, buf, SKIP_W * SKIP_H * BPP, &r));
}

static void test_skip_pclk_dead_and_skipped_line_href_timeouts(void)
{
  platform_cam_result_t r;

  cfg.skip = 1U;
  fake_dvp.dead_pclk_line = 2;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_PCLK_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));

  setUp();
  cfg.skip = 1U;
  cfg.href_timeout_us = 5U;       /* 480 тактів: до лінії 0 (пауза 300 + гасіння 120) вистачає, а лінія 1 (640) триває довше */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_HREF_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_dvp.irq_saves - fake_dvp.irq_restores);

  setUp();
  cfg.skip = 1U;
  cfg.href_timeout_us = 5U;
  fake_dvp.no_href_after = 1;     /* після лінії 0 HREF не піднімається: пропущена лінія 1 не починається */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_HREF_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
}

static void test_start_mid_frame_waits_for_next_vsync(void)
{
  platform_cam_result_t r;

  /* старт посеред імпульсу VSYNC і посеред ліній — кадр має бути цілим */
  fake_dvp.start_step = 7U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  setUp();
  fake_dvp.start_step = 200U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
}

static void test_longer_lines_are_cut_and_slow_pclk(void)
{
  platform_cam_result_t r;

  fake_dvp.extra_bytes = 6U;      /* камера дає ширший кадр, ніж налаштовано */
  fake_dvp.half_period = 5U;      /* повільніший PCLK */
  cfg.irq_lock_per_line = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT32(0U, fake_dvp.irq_saves);
}

static void test_short_line_reported(void)
{
  platform_cam_result_t r;

  fake_dvp.short_line = 2;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_SHORT_FRAME, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(1U, r.short_lines);
  TEST_ASSERT_EQUAL_UINT16(H, r.lines);
  TEST_ASSERT_EQUAL_UINT32(LINE * H - 3U, r.bytes);
}

static void test_timeouts(void)
{
  platform_cam_result_t r;

  fake_dvp.no_vsync = 1;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(0U, r.lines);
  /* тайм-аут VSYNC = 1000 мкс = 96 000 тактів; один крок моделі — 10 тактів */
  TEST_ASSERT_UINT32_WITHIN(200U, 96000U, r.cycles);

  setUp();
  /* PCLK зупиняється посеред кадру, який захоплюємо: старт у хвості попереднього
   * кадру (20 + 30 + 5·(12 + 16·4) + 25 = 455 кроків), інакше алгоритм чесно
   * пропускає поточний кадр і помирає на лінії 0 наступного */
  fake_dvp.start_step = 440U;
  fake_dvp.dead_pclk_line = 3;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_PCLK_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(4U, r.lines);
  TEST_ASSERT_EQUAL_UINT32(fake_dvp.irq_saves, fake_dvp.irq_restores);

  setUp();
  fake_dvp.no_href_after = 1;
  cfg.href_timeout_us = 5U;   /* 480 тактів = 48 кроків: менше, ніж до наступного кадру */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_HREF_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT16(1U, r.lines);
}

static void test_vsync_glitch_rejected(void)
{
  platform_cam_result_t r;

  /* Старт у гасінні лінії 0; у гасінні лінії 2 (крок кадру 50 + 2·76 + 1) —
   * завада на VSYNC шириною 3 кроки = 30 тактів ≈ 0,3 мкс. Справжній імпульс —
   * 20 кроків = 200 тактів ≈ 2,1 мкс. */
  fake_dvp.start_step   = 55U;
  fake_dvp.glitch_at    = 203U;
  fake_dvp.glitch_steps = 3U;

  /* без фільтра завада приймається за початок кадру: кадр зшитий з двох */
  cfg.vsync_min_us = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_NOT_EQUAL(fake_dvp_byte(0U, 0U), buf[0]);
  TEST_ASSERT_EQUAL_UINT16(0U, r.vsync_glitches);

  /* з фільтром 1 мкс = 96 тактів: завада відкинута, кадр цілий */
  setUp();
  fake_dvp.start_step   = 55U;
  fake_dvp.glitch_at    = 203U;
  fake_dvp.glitch_steps = 3U;
  cfg.vsync_min_us = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT16(1U, r.vsync_glitches);

  /* лише завади, справжнього VSYNC немає: вихід за загальною межею 3 × тайм-аут */
  setUp();
  fake_dvp.no_vsync     = 1;
  fake_dvp.glitch_at    = 203U;
  fake_dvp.glitch_steps = 3U;
  cfg.vsync_min_us = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_TRUE(r.vsync_glitches > 50U);           /* 288 000 тактів / 4 550 на кадр моделі */
  TEST_ASSERT_UINT32_WITHIN(10000U, 3U * 96000U, r.cycles);
  TEST_ASSERT_EQUAL_UINT16(0U, r.lines);
}

static void test_bad_arguments(void)
{
  platform_cam_result_t r;

  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_OVERFLOW, Platform_CameraCapture(&cfg, buf, LINE * H - 1U, &r));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraCapture(NULL, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraCapture(&cfg, NULL, sizeof(buf), &r));
  cfg.height = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  cfg.height = H;
  cfg.pclk_spin_max = 0U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraCapture(&cfg, buf, sizeof(buf), NULL));
  cfg.pclk_spin_max = 200U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), NULL));
  TEST_ASSERT_EQUAL_UINT32(0U, fake_dvp.irq_saves - fake_dvp.irq_restores);
}


/* ---- K04: хуки вікна зйомки (on_frame_start / on_line_end / on_frame_end) ---------------- */

static unsigned h_start;
static unsigned h_lines;
static unsigned h_end;
static int      h_bad;                 /* порушення порядку або маски */
static unsigned h_irq_at_line_hook;    /* глибина маскування, побачена в on_line_end */
static unsigned h_step_at_start;

static void hook_start(void)
{
  h_start++;
  h_step_at_start = fake_dvp.step;
  if ((h_lines != 0U) || (h_end != 0U) || (fake_dvp.irq_depth != 0U))
  {
    h_bad = 1;
  }
}

static void hook_line(uint32_t next_line_us)
{
  (void)next_line_us;
  h_lines++;
  h_irq_at_line_hook += fake_dvp.irq_depth;
  if ((h_start != 1U) || (h_end != 0U))
  {
    h_bad = 1;
  }
}

static void hook_end(void)
{
  h_end++;
  if ((h_start != 1U) || (fake_dvp.irq_depth != 0U))
  {
    h_bad = 1;
  }
}

static void set_hooks(void)
{
  h_start = 0U;
  h_lines = 0U;
  h_end = 0U;
  h_bad = 0;
  h_irq_at_line_hook = 0U;
  cfg.on_frame_start = hook_start;
  cfg.on_line_end = hook_line;
  cfg.on_frame_end = hook_end;
}

static void test_hooks_open_after_vsync_and_call_per_line_outside_the_mask(void)
{
  platform_cam_result_t r;

  set_hooks();
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT(1U, h_start);
  TEST_ASSERT_EQUAL_UINT(H, h_lines);                 /* по одному на кожну прочитану лінію */
  TEST_ASSERT_EQUAL_UINT(1U, h_end);
  TEST_ASSERT_EQUAL_UINT(0U, h_irq_at_line_hook);     /* переривання вже розмасковано */
  TEST_ASSERT_EQUAL_INT(0, h_bad);
  TEST_ASSERT_TRUE_MESSAGE(h_step_at_start > fake_dvp.vsync_steps, "після пошуку VSYNC, а не до нього");
}

static void test_hooks_skip_mode_calls_line_hook_only_for_read_lines(void)
{
  platform_cam_result_t r;

  set_hooks();
  cfg.skip = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(SKIP_H, h_lines);            /* пропущені лінії — без маски й без хука */
  TEST_ASSERT_EQUAL_UINT(1U, h_start);
  TEST_ASSERT_EQUAL_UINT(1U, h_end);
  TEST_ASSERT_EQUAL_INT(0, h_bad);
}

static void test_hooks_not_called_when_vsync_never_comes(void)
{
  platform_cam_result_t r;

  set_hooks();
  fake_dvp.no_vsync = 1;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(0U, h_start);                /* вікно не відкривалось взагалі */
  TEST_ASSERT_EQUAL_UINT(0U, h_lines);
  TEST_ASSERT_EQUAL_UINT(0U, h_end);                  /* а отже, і не закривалось */

  setUp();
  set_hooks();
  fake_dvp.no_vsync = 1;
  fake_dvp.glitch_at = 203U;                          /* лише завади: «кадру» теж немає */
  fake_dvp.glitch_steps = 3U;
  cfg.vsync_min_us = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(0U, h_start + h_lines + h_end);
}

static void test_hooks_end_is_paired_on_every_error_after_start(void)
{
  platform_cam_result_t r;

  set_hooks();
  fake_dvp.start_step = 440U;
  fake_dvp.dead_pclk_line = 3;                        /* PCLK завмер на лінії 3 */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_PCLK_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(1U, h_start);
  TEST_ASSERT_EQUAL_UINT(3U, h_lines);                /* лінія з помилкою хука не дає */
  TEST_ASSERT_EQUAL_UINT(1U, h_end);
  TEST_ASSERT_EQUAL_INT(0, h_bad);

  setUp();
  set_hooks();
  fake_dvp.no_href_after = 1;
  cfg.href_timeout_us = 5U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_HREF_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(1U, h_start);
  TEST_ASSERT_EQUAL_UINT(1U, h_lines);
  TEST_ASSERT_EQUAL_UINT(1U, h_end);

  setUp();
  set_hooks();
  fake_dvp.short_line = 2;                            /* коротка лінія — статус після кадру, хуки нормально */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_SHORT_FRAME, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(H, h_lines);
  TEST_ASSERT_EQUAL_UINT(1U, h_end);
}

static void test_hooks_not_called_for_bad_arguments_and_null_hooks_are_fine(void)
{
  platform_cam_result_t r;

  set_hooks();
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_OVERFLOW, Platform_CameraCapture(&cfg, buf, LINE * H - 1U, &r));
  TEST_ASSERT_EQUAL_UINT(0U, h_start + h_lines + h_end);

  cfg.on_frame_start = NULL;
  cfg.on_line_end = NULL;
  cfg.on_frame_end = NULL;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(0U, h_start + h_lines + h_end);
}

/* ---- K04 (short_frame): час до наступної лінії і пізній прихід -------------------------- */

#define SLOW_CYC_PER_READ  1000U   /* 1 крок моделі ≈ 10,4 мкс: крок ліній ≈ 0,8 мс, як «справжній» */

static uint32_t g_next_us[H];
static unsigned g_line;
static int      g_late_at = -1;     /* на якій лінії хук «засинає» надто довго */
static uint32_t g_margin_steps;     /* хук спить до next_line_us мінус стільки кроків */

static void advance_steps(uint32_t n)
{
  fake_dvp.step += n;
  fake_platform.cycles += n * fake_dvp.cycles_per_read;
}

static uint32_t us_to_steps(uint32_t us)
{
  return (uint32_t)(((uint64_t)us * (fake_platform.cpu_hz / 1000000U)) / fake_dvp.cycles_per_read);
}

/* Хук «ОС»: спить до наступної лінії мінус запас; на лінії g_late_at — повертається посеред неї */
static void hook_sleeper(uint32_t next_line_us)
{
  if (g_line < H)
  {
    g_next_us[g_line] = next_line_us;
  }
  if ((int)g_line == g_late_at)
  {
    advance_steps(fake_dvp.blank_steps + 4U);      /* HREF наступної лінії вже 4 кроки як 1 */
  }
  else if (us_to_steps(next_line_us) > g_margin_steps)
  {
    advance_steps(us_to_steps(next_line_us) - g_margin_steps);
  }
  g_line++;
}

static void slow_setup(void)
{
  fake_dvp.cycles_per_read = SLOW_CYC_PER_READ;
  cfg.vsync_timeout_us = 100000U;
  cfg.href_timeout_us = 10000U;
  cfg.on_line_end = hook_sleeper;
  memset(g_next_us, 0, sizeof(g_next_us));
  g_line = 0U;
  g_late_at = -1;
  g_margin_steps = 2U;
}

static void test_line_end_reports_time_to_next_line(void)
{
  platform_cam_result_t r;
  uint32_t period_us = (uint32_t)(((uint64_t)(fake_dvp.blank_steps + LINE * 4U) * SLOW_CYC_PER_READ) / 96U);

  slow_setup();
  g_margin_steps = 1000U;                           /* не спить: лише записує оцінки */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT32(0U, g_next_us[0]);       /* після першої лінії кроку ще не знаємо */
  for (unsigned y = 1U; y < H; y++)
  {
    TEST_ASSERT_TRUE_MESSAGE(g_next_us[y] > 0U, "оцінка є з другої лінії");
    TEST_ASSERT_TRUE_MESSAGE(g_next_us[y] < period_us, "до наступної лінії менше за крок");
  }
  TEST_ASSERT_EQUAL_UINT(0U, r.late_lines);
}

/* «ОС» спить, скільки дозволено, і прокидається за 2 кроки до HREF — кадр цілий */
static void test_sleeping_until_next_line_keeps_frame_whole(void)
{
  platform_cam_result_t r;

  slow_setup();
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  assert_frame_ok();
  TEST_ASSERT_EQUAL_UINT(0U, r.short_lines);
  TEST_ASSERT_EQUAL_UINT(0U, r.late_lines);
}

/* Стенд b153f2c: задачу витіснили, і вона повернулась посеред лінії — лінія коротка й позначена */
static void test_return_in_the_middle_of_line_is_counted_late(void)
{
  platform_cam_result_t r;

  slow_setup();
  g_late_at = 2;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_SHORT_FRAME, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_UINT(1U, r.late_lines);
  TEST_ASSERT_EQUAL_UINT(1U, r.short_lines);
  TEST_ASSERT_EQUAL_UINT32(0U, g_next_us[3]);       /* після пізньої лінії кроку не знаємо — не спимо */
  TEST_ASSERT_TRUE(g_next_us[4] > 0U);              /* і знову знаємо після вчасної */
}

/* Вікно для DHT11: відкрите лише між знайденим VSYNC і кінцем кадру */
static int g_window_in_hook;

static void hook_window(uint32_t next_line_us)
{
  (void)next_line_us;
  g_window_in_hook += Platform_CameraWindowActive();
}

static void test_window_flag_is_set_only_while_reading_lines(void)
{
  platform_cam_result_t r;

  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());
  g_window_in_hook = 0;
  cfg.on_line_end = hook_window;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_INT((int)H, g_window_in_hook);
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());

  fake_dvp.no_vsync = 1;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraCapture(&cfg, buf, sizeof(buf), &r));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());
}

/* short_frame (K04, стенд): переривання на самому фронті HREF затримувало його виявлення, перші байти
 * лінії губились, а лінія не позначалась late. Тепер фронт лінії з передбаченням ловиться під маскою:
 * ISR на фронті лишається можливою лише для перших двох ліній кадру (кроку ще немає) */
static void isr_count_from_frame_start(void)
{
  fake_dvp.isr_hits = 0U;   /* до VSYNC модель пройшла попередній кадр — його фронти не рахуємо */
}

static void test_isr_at_href_rise_does_not_cut_predicted_lines(void)
{
  platform_cam_result_t r;
  platform_cam_status_t st;

  fake_dvp.blank_steps = 20000U;   /* гасіння ≈ 2 мс при 96 МГц: є час до маски без неї */
  fake_dvp.isr_steps = 9U;         /* «ISR» ≈ 2 байти лінії */
  cfg.href_timeout_us = 5000U;
  cfg.vsync_timeout_us = 200000U;
  cfg.on_frame_start = isr_count_from_frame_start;
  st = Platform_CameraCapture(&cfg, buf, sizeof(buf), &r);
  TEST_ASSERT_EQUAL_UINT32(2U, fake_dvp.isr_hits);      /* лише лінії 0 і 1 */
  TEST_ASSERT_EQUAL_UINT16(2U, r.short_lines);
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_SHORT_FRAME, st);
  for (uint32_t y = 2U; y < H; y++)
  {
    for (uint32_t x = 0U; x < LINE; x++)
    {
      TEST_ASSERT_EQUAL_HEX8(fake_dvp_byte(y, x), buf[y * LINE + x]);
    }
  }
  TEST_ASSERT_EQUAL_UINT32(fake_dvp.irq_saves, fake_dvp.irq_restores);
  TEST_ASSERT_EQUAL_UINT32(1U, fake_dvp.irq_depth_max);
}

/* ---- ЛР5 (K05): кадр по кроках (AO Camera) ------------------------------------------- */

static void test_steps_give_the_same_frame_as_blocking_capture(void)
{
  platform_cam_capture_t c;
  platform_cam_result_t  r;
  unsigned polls = 0U;
  unsigned reads = 0U;
  int found;

  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraStart(&c, &cfg, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());
  do
  {
    found = Platform_CameraSearch(&c);   /* одне читання VSYNC за виклик */
    polls++;
  } while (found == 0);
  TEST_ASSERT_EQUAL_INT(1, found);
  TEST_ASSERT_TRUE(polls > 1U);
  TEST_ASSERT_EQUAL_INT(1, Platform_CameraWindowActive());
  while (Platform_CameraMoreLines(&c))
  {
    TEST_ASSERT_EQUAL_INT(PLATFORM_CAM_LINE_READ, Platform_CameraLine(&c, NULL));
    reads++;
  }
  TEST_ASSERT_EQUAL_UINT(H, reads);
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraFinish(&c, &r));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());
  TEST_ASSERT_EQUAL_UINT32(LINE * H, r.bytes);
  TEST_ASSERT_EQUAL_UINT16(H, r.lines);
  assert_frame_ok();
}

static void test_step_line_reports_skipped_lines(void)
{
  platform_cam_capture_t c;
  platform_cam_result_t  r;
  unsigned read = 0U;
  unsigned skipped = 0U;

  cfg.skip = 1U;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraStart(&c, &cfg, buf, sizeof(buf)));
  while (Platform_CameraSearch(&c) == 0)
  {
  }
  while (Platform_CameraMoreLines(&c))
  {
    int k = Platform_CameraLine(&c, NULL);

    read += (k == PLATFORM_CAM_LINE_READ) ? 1U : 0U;
    skipped += (k == PLATFORM_CAM_LINE_SKIPPED) ? 1U : 0U;
  }
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraFinish(&c, &r));
  TEST_ASSERT_EQUAL_UINT((H + 1U) / 2U, read);
  TEST_ASSERT_EQUAL_UINT(H / 2U, skipped);
}

static void test_finish_before_frame_or_mid_frame_closes_window(void)
{
  platform_cam_capture_t c;
  platform_cam_result_t  r;

  /* Пошук перервано (CANCEL): кадру немає, вікно й не відкривалось */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraStart(&c, &cfg, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraSearch(&c));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraFinish(&c, &r));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());

  /* Посеред кадру: вікно закривається, решта ліній не прочитана — кадр неповний */
  fake_dvp_reset(LINE, H);
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraStart(&c, &cfg, buf, sizeof(buf)));
  while (Platform_CameraSearch(&c) == 0)
  {
  }
  TEST_ASSERT_EQUAL_INT(PLATFORM_CAM_LINE_READ, Platform_CameraLine(&c, NULL));
  TEST_ASSERT_EQUAL_INT(1, Platform_CameraWindowActive());
  (void)Platform_CameraFinish(&c, &r);
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraWindowActive());
  TEST_ASSERT_EQUAL_UINT16(1U, r.lines);
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraMoreLines(&c));
  TEST_ASSERT_EQUAL_INT(PLATFORM_CAM_LINE_ERR, Platform_CameraLine(&c, NULL));
}

static void test_step_search_times_out_without_vsync_and_bad_args(void)
{
  platform_cam_capture_t c;
  int found;

  fake_dvp.no_vsync = 1;
  TEST_ASSERT_EQUAL(PLATFORM_CAM_OK, Platform_CameraStart(&c, &cfg, buf, sizeof(buf)));
  do
  {
    found = Platform_CameraSearch(&c);
  } while (found == 0);
  TEST_ASSERT_EQUAL_INT(-1, found);
  TEST_ASSERT_EQUAL_INT(-1, Platform_CameraSearch(&c));   /* далі — та сама помилка */
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_VSYNC_TIMEOUT, Platform_CameraFinish(&c, NULL));

  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraStart(NULL, &cfg, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_OVERFLOW, Platform_CameraStart(&c, &cfg, buf, 4U));
  TEST_ASSERT_EQUAL_INT(-1, Platform_CameraSearch(&c));
  TEST_ASSERT_EQUAL_INT(-1, Platform_CameraSearch(NULL));
  TEST_ASSERT_EQUAL_INT(0, Platform_CameraMoreLines(NULL));
  TEST_ASSERT_EQUAL(PLATFORM_CAM_ERR_ARG, Platform_CameraFinish(NULL, NULL));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_full_frame_bytes_match);
  RUN_TEST(test_skip_reads_every_second_pixel_and_line);
  RUN_TEST(test_skip_works_from_mid_frame_and_with_wider_camera_lines);
  RUN_TEST(test_default_mode_reports_full_geometry_and_is_unchanged);
  RUN_TEST(test_skip_short_line_counts_by_source_bytes);
  RUN_TEST(test_skip_buffer_needs_only_the_reduced_frame);
  RUN_TEST(test_skip_pclk_dead_and_skipped_line_href_timeouts);
  RUN_TEST(test_start_mid_frame_waits_for_next_vsync);
  RUN_TEST(test_longer_lines_are_cut_and_slow_pclk);
  RUN_TEST(test_short_line_reported);
  RUN_TEST(test_timeouts);
  RUN_TEST(test_vsync_glitch_rejected);
  RUN_TEST(test_bad_arguments);
  RUN_TEST(test_hooks_open_after_vsync_and_call_per_line_outside_the_mask);
  RUN_TEST(test_hooks_skip_mode_calls_line_hook_only_for_read_lines);
  RUN_TEST(test_hooks_not_called_when_vsync_never_comes);
  RUN_TEST(test_hooks_end_is_paired_on_every_error_after_start);
  RUN_TEST(test_hooks_not_called_for_bad_arguments_and_null_hooks_are_fine);
  RUN_TEST(test_line_end_reports_time_to_next_line);
  RUN_TEST(test_sleeping_until_next_line_keeps_frame_whole);
  RUN_TEST(test_return_in_the_middle_of_line_is_counted_late);
  RUN_TEST(test_window_flag_is_set_only_while_reading_lines);
  RUN_TEST(test_isr_at_href_rise_does_not_cut_predicted_lines);
  RUN_TEST(test_steps_give_the_same_frame_as_blocking_capture);
  RUN_TEST(test_step_line_reports_skipped_lines);
  RUN_TEST(test_finish_before_frame_or_mid_frame_closes_window);
  RUN_TEST(test_step_search_times_out_without_vsync_and_bad_args);
  return UNITY_END();
}
