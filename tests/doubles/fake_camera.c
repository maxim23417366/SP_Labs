/**
  * @file    fake_camera.c
  * @brief   ЛР3 (I07): Platform_CameraCapture() для тестів App/. Кадр — байти
  *          (uint8_t)i, тож CRC-32 кадру відома заздалегідь.
  */
#include "fake_camera.h"

#include <string.h>

fake_camera_t fake_camera;

void fake_camera_reset(void)
{
  memset(&fake_camera, 0, sizeof(fake_camera));
  fake_camera.status = PLATFORM_CAM_OK;
  fake_camera.cycles = 530000U;
}

/* ---- ЛР5 (K05): кадр по кроках ------------------------------------------------------ */

platform_cam_status_t Platform_CameraStart(platform_cam_capture_t *c, const platform_cam_cfg_t *cfg,
                                           uint8_t *buf, size_t cap)
{
  memset(c, 0, sizeof(*c));
  fake_camera.calls++;
  fake_camera.last_cfg = *cfg;
  fake_camera.last_cap = cap;
  c->cfg = cfg;
  c->buf = buf;
  c->step = (cfg->skip != 0U) ? 2U : 1U;
  c->r.width  = (uint16_t)((cfg->width + c->step - 1U) / c->step);
  c->r.height = (uint16_t)((cfg->height + c->step - 1U) / c->step);
  c->out_line_bytes = (uint32_t)c->r.width * cfg->bytes_per_pixel;
  c->t0 = 1U;   /* фаза: 1 — пошук, 2 — лінії, 3 — кінець */
  c->phase = 1U;
  if (cap < (size_t)c->out_line_bytes * c->r.height)
  {
    c->st = PLATFORM_CAM_ERR_OVERFLOW;
    c->phase = 3U;
  }
  return c->st;
}

int Platform_CameraSearch(platform_cam_capture_t *c)
{
  fake_camera.searches++;
  if (c->phase != 1U)
  {
    return (c->phase == 2U) ? 1 : -1;
  }
  if (fake_camera.status == PLATFORM_CAM_ERR_VSYNC_TIMEOUT)
  {
    if (++c->t_phase >= fake_camera.search_polls + 1U)
    {
      c->st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
      c->phase = 3U;
      return -1;
    }
    return 0;
  }
  if (c->t_phase++ < fake_camera.search_polls)
  {
    return 0;
  }
  c->phase = 2U;
  c->started = 1U;
  fake_camera.window = 1;
  if (fake_camera.on_capture != NULL)
  {
    fake_camera.on_capture();
  }
  return 1;
}

int Platform_CameraMoreLines(const platform_cam_capture_t *c)
{
  return ((c->phase == 2U) && (c->st == PLATFORM_CAM_OK) && (c->y < c->cfg->height)) ? 1 : 0;
}

int Platform_CameraLine(platform_cam_capture_t *c, uint32_t *next_us)
{
  if (next_us != NULL)
  {
    *next_us = 0U;
  }
  if (!Platform_CameraMoreLines(c))
  {
    return PLATFORM_CAM_LINE_ERR;
  }
  fake_camera.lines_read++;
  if ((c->step != 1U) && ((c->y % c->step) != 0U))
  {
    c->y++;
    if (next_us != NULL)
    {
      *next_us = fake_camera.next_line_us;
    }
    return PLATFORM_CAM_LINE_SKIPPED;
  }
  if ((fake_camera.fail_at_line != 0U) && ((c->y + 1U) == fake_camera.fail_at_line))
  {
    c->st = (fake_camera.status != PLATFORM_CAM_OK) ? fake_camera.status : PLATFORM_CAM_ERR_HREF_TIMEOUT;
    c->y++;
    return PLATFORM_CAM_LINE_ERR;
  }
  {
    uint8_t *p = c->buf + (size_t)(c->y / c->step) * c->out_line_bytes;

    for (uint32_t i = 0U; i < c->out_line_bytes; i++)
    {
      size_t at = ((size_t)(c->y / c->step) * c->out_line_bytes) + i;

      p[i] = (uint8_t)at;
    }
    c->r.bytes += c->out_line_bytes;
    c->r.lines++;
  }
  c->y++;
  if (next_us != NULL)
  {
    *next_us = fake_camera.next_line_us;
  }
  return PLATFORM_CAM_LINE_READ;
}

platform_cam_status_t Platform_CameraFinish(platform_cam_capture_t *c, platform_cam_result_t *res)
{
  platform_cam_status_t st = c->st;

  if ((st == PLATFORM_CAM_OK) && (c->phase != 2U))
  {
    st = PLATFORM_CAM_ERR_VSYNC_TIMEOUT;
  }
  if ((st == PLATFORM_CAM_OK) && (fake_camera.short_lines != 0U))
  {
    st = PLATFORM_CAM_ERR_SHORT_FRAME;
  }
  if ((st == PLATFORM_CAM_OK) && (fake_camera.status != PLATFORM_CAM_OK) && (fake_camera.fail_at_line == 0U))
  {
    st = fake_camera.status;
  }
  c->r.cycles = fake_camera.cycles;
  c->r.short_lines = fake_camera.short_lines;
  c->r.late_lines = fake_camera.late_lines;
  c->r.vsync_glitches = fake_camera.vsync_glitches;
  c->phase = 3U;
  fake_camera.window = 0;
  if (res != NULL)
  {
    *res = c->r;
  }
  c->st = st;
  return st;
}

platform_cam_status_t Platform_CameraCapture(const platform_cam_cfg_t *cfg, uint8_t *buf,
                                             size_t cap, platform_cam_result_t *res)
{
  size_t need;

  fake_camera.calls++;
  if ((cfg == NULL) || (buf == NULL) || (res == NULL))
  {
    return PLATFORM_CAM_ERR_ARG;
  }
  fake_camera.last_cfg = *cfg;
  fake_camera.last_cap = cap;
  memset(res, 0, sizeof(*res));
  /* K04: режим пропуску — кадр у буфері вдвічі менший по обох осях (округлено вгору) */
  res->width  = (uint16_t)((cfg->skip != 0U) ? ((cfg->width + 1U) / 2U) : cfg->width);
  res->height = (uint16_t)((cfg->skip != 0U) ? ((cfg->height + 1U) / 2U) : cfg->height);
  need = (size_t)res->width * res->height * cfg->bytes_per_pixel;
  if (cap < need)
  {
    return PLATFORM_CAM_ERR_OVERFLOW;
  }
  res->cycles = fake_camera.cycles;
  res->vsync_glitches = fake_camera.vsync_glitches;
  if (fake_camera.status == PLATFORM_CAM_ERR_VSYNC_TIMEOUT)
  {
    if (fake_camera.on_capture != NULL)
    {
      fake_camera.on_capture();
    }
    return fake_camera.status;           /* кадр не почався: 0 байтів, хуки вікна не викликані */
  }
  /* K04: як справжня Platform_CameraCapture — VSYNC знайдено, тоді вікно: on_frame_start,
   * on_capture (посеред вікна), on_line_end на кожну лінію, on_frame_end */
  if (cfg->on_frame_start != NULL)
  {
    cfg->on_frame_start();
  }
  if (fake_camera.on_capture != NULL)
  {
    fake_camera.on_capture();
  }
  for (size_t i = 0U; i < need; i++)
  {
    buf[i] = (uint8_t)i;
  }
  res->bytes = (uint32_t)need;
  res->lines = res->height;
  res->short_lines = fake_camera.short_lines;
  res->late_lines = fake_camera.late_lines;
  for (uint16_t y = 0U; (y < res->height) && (cfg->on_line_end != NULL); y++)
  {
    cfg->on_line_end(fake_camera.next_line_us);
  }
  if (cfg->on_frame_end != NULL)
  {
    cfg->on_frame_end();
  }
  return fake_camera.status;
}
