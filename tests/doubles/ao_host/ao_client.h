/**
  * @file    ao_client.h
  * @brief   Клієнт AO-власника для тестів: запам'ятовує всі отримані події.
  */
#ifndef AO_CLIENT_H
#define AO_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#include "ao_events.h"

#define AO_CLIENT_LOG  128U

typedef struct
{
    QActive super;
    size_t  n;
    union
    {
        QEvt         e;
        BusDoneEvt   bus;
        FlashDoneEvt flash;
        LogIdEvt store;
        CaptureDoneEvt cam;
    } got[AO_CLIENT_LOG];
} ao_client_t;

void ao_client_start(ao_client_t *c, uint8_t prio, uint16_t queue_len);

#endif /* AO_CLIENT_H */
