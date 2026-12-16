/**
  ******************************************************************************
  * @file    frames.h
  * @brief   Сховище кадрів у W25Q64 (FR-07, FR-08): монтування при старті і доступ до
  *          frame_store_t. ЛР3–ЛР4 писали кадр блокувально через FrameStore_GetOps() і мали
  *          стендові команди; у ЛР5 (K05, K06) кадр кроками пише AO Camera через AO Flash
  *          (ao_camera.c), заголовок має event_seq = ID події MOTION / TAMPER.
  ******************************************************************************
  */
#ifndef FRAMES_H
#define FRAMES_H

#include <stdbool.h>

#include "frame_store.h"

/* Прочитати заголовки слотів (≈ 12 мс) і надрукувати FRM,MOUNT,... */
void Frames_Init(void);

bool Frames_Ready(void);

frame_store_t *Frames_Store(void);

#endif /* FRAMES_H */
