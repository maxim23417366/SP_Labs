/**
  ******************************************************************************
  * @file    camera.h
  * @brief   Лічильники кадрів тривоги і рядок DIAG name=camera (формат ЛР3–ЛР4, I10).
  *
  *          ЛР5 (K05, K06): кадр тривоги знімає і записує AO Camera (App/ao/ao_camera.c), вона ж
  *          веде ці лічильники і друкує рядки. Задачу camera ЛР3–ЛР4 (camera.c) прибрано.
  ******************************************************************************
  */
#ifndef CAMERA_H
#define CAMERA_H

#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint32_t accepted;       /* запитів прийнято */
    uint32_t rejected;       /* відхилено: кадр попередньої тривоги ще йде / уже один чекає / id = 0 */
    uint32_t stored;         /* кадр записано у Flash */
    uint32_t capture_err;    /* кадр не захоплено */
    uint32_t store_err;      /* кадр не записано (Flash / тайм-аут) */
    uint32_t deferred;       /* запит чекав кінця команди CAM … або експорту */
} camera_stats_t;

/* Рядки STATS:
 *   DIAG name=camera accepted= rejected= stored= capture_err= store_err= pending=
 *   DIAG name=capgate windows= deferred_logger= deferred_env= deferred_storage= deferred_cmd=
 *                     unguarded= late_lines=
 * Сильна — AO Camera; слабка (sl_diag.c) нічого не друкує (збірки App/ без AO). */
void Camera_PrintDiag(void);

#endif /* CAMERA_H */
