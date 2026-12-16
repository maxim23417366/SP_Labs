/**
  ******************************************************************************
  * @file    sl_camera_link.c
  * @brief   Слабка SmartLock_LockDiag() (sl_camera_link.h). ЛР3–ЛР4: тут був список запитів
  *          кадру з прив'язкою до подій; у ЛР5 (K05, K06) його веде AO Lock (ao_lock.c).
  ******************************************************************************
  */
#include "sl_camera_link.h"

__attribute__((weak)) bool SmartLock_LockDiag(uint8_t *state, uint32_t *ignored, uint32_t *cam_rejected,
                                              sl_camlink_stats_t *cam, unsigned *pending)
{
    (void)state;
    (void)ignored;
    (void)cam_rejected;
    (void)cam;
    (void)pending;
    return false;
}
