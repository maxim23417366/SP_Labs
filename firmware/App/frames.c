/**
  ******************************************************************************
  * @file    frames.c
  * @brief   Кадри у W25Q64 для прикладної логіки і стенда (див. frames.h).
  *
  *          Рядок UART: FRM,MOUNT,frames=...,next_id=...,us=...
  ******************************************************************************
  */
#include "frames.h"

#include <stdio.h>

#include "app.h"
#include "platform.h"
#include "stand_test.h"

static frame_store_t s_fs;
static bool          s_ready;

static uint32_t elapsed_us(uint32_t start)
{
  return Platform_CyclesToUs(Platform_Cycles() - start);
}

void Frames_Init(void)
{
  uint32_t t0;
  dev_status_t st;

  s_ready = false;
  if (app_devices.flash_status != DEV_OK)
  {
    printf("FRM,MOUNT,err=%s,note=flash_absent\r\n", StandTest_ErrStr(app_devices.flash_status));
    return;
  }

  t0 = Platform_Cycles();
  st = frame_store_mount(&s_fs, &app_devices.flash);
  if (st != DEV_OK)
  {
    printf("FRM,MOUNT,err=%s\r\n", StandTest_ErrStr(st));
    return;
  }
  s_ready = true;
  printf("FRM,MOUNT,frames=%lu,next_id=%lu,us=%lu\r\n", (unsigned long)s_fs.valid_frames,
         (unsigned long)s_fs.next_id, (unsigned long)elapsed_us(t0));
}

bool Frames_Ready(void)
{
  return s_ready;
}

frame_store_t *Frames_Store(void)
{
  return &s_fs;
}
