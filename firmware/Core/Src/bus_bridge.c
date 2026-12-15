/**
  ******************************************************************************
  * @file    bus_bridge.c
  * @brief   ЛР5 (H02): задачі ЛР4 користуються I2C1 через AO I2cBus (див. bus_bridge.h).
  *
  *          Поки Security, Env і Camera — задачі FreeRTOS, вони не можуть прийняти
  *          BUS_DONE в черзі AO, а ходити до шини повз I2cBus не можна: власник один.
  *          Тому Platform (dev_i2c_bus_t, SCCB, probe) викликає Platform_BusOwnerXfer(),
  *          а той шле BUS_REQ і засинає до BUS_DONE.
  *
  *          Поштова скринька — структура QActive лише з чергою FreeRTOS: без задачі,
  *          станів і реєстрації в QF. Порту ports/freertos для надсилання більшого й не
  *          треба. Скринька одна, тож задачі чергуються на м'ютексі mI2c (той самий
  *          тайм-аут 30 мс, що в ЛР4), але сам обмін виконує лише I2cBus.
  *
  *          Очікування відповіді — без тайм-ауту: I2cBus відповідає на кожен запит,
  *          у fault теж.
  ******************************************************************************
  */
#include "bus_bridge.h"

#include <stdio.h>
#include <string.h>

#include "ao_i2cbus.h"
#include "ao_meter.h"
#include "platform.h"
#include "platform_os.h"

Q_DEFINE_THIS_MODULE("bus_bridge")

static QActive  l_box;
static QEvtPtr  l_boxSto[1];   /* один запит у польоті — одна відповідь */
static uint16_t l_tag;
static bool     l_ready;
static ao_meter_t l_wait;      /* BUS_REQ → BUS_DONE у задачі-клієнті; під mI2c */

void BusBridge_Init(void)
{
    l_box.eQueue = xQueueCreateStatic(Q_DIM(l_boxSto), sizeof(l_boxSto[0]), (uint8_t *)l_boxSto,
                                      &l_box.osObject.queue);
    Q_ASSERT_ID(10, l_box.eQueue != (QueueHandle_t)0);
    l_ready = true;
}

/* Сильна версія; слабка (platform_bus.c) повертає false — тоді Platform іде до HAL сам */
bool Platform_BusOwnerXfer(platform_bus_op_t op, uint8_t addr7, uint8_t reg, uint8_t *data,
                           size_t len, dev_status_t *st)
{
    QEvtPtr           reply;
    BusDoneEvt const *d;
    ao_meter_t        w;

    if (!l_ready || !platform_os_running())
    {
        return false;   /* до старту ядра (App_Init, self-test) шиною користується лише main() */
    }
    if (((op == PLATFORM_BUS_WRITE) && ((len == 0U) || (len > BUS_WR_MAX))) ||
        ((op == PLATFORM_BUS_READ_REG) && ((len == 0U) || (len > BUS_RD_MAX))))
    {
        *st = DEV_ERR_PARAM;
        return true;
    }
    if (!platform_os_lock(PLATFORM_LOCK_I2C, TBD_I2C_MUTEX_MS))
    {
        *st = DEV_ERR_TIMEOUT;
        return true;
    }

    l_tag++;
    AoMeter_start(&l_wait);
    switch (op)
    {
        case PLATFORM_BUS_WRITE:
            I2cBus_postWrite(&l_box, l_tag, addr7, data, (uint8_t)len);
            break;
        case PLATFORM_BUS_READ_REG:
            I2cBus_postRead(&l_box, l_tag, addr7, reg, (uint8_t)len);
            break;
        case PLATFORM_BUS_SCCB_READ:
            I2cBus_postSccbRead(&l_box, l_tag, addr7, reg);
            break;
        default:
            I2cBus_postProbe(&l_box, l_tag, addr7);
            break;
    }

    (void)xQueueReceive(l_box.eQueue, &reply, portMAX_DELAY);
    AoMeter_stop(&l_wait);
    d = (BusDoneEvt const *)reply.e;
    Q_ASSERT_ID(20, (d->super.sig == (QSignal)BUS_DONE_SIG) && (d->tag == l_tag));
    *st = d->st;
    if ((d->st == DEV_OK) && (d->len > 0U))
    {
        memcpy(data, d->data, d->len);
    }
    QF_gc(reply.e);
    w = l_wait;   /* до unlock: наступна задача перезапише мітки */

    platform_os_unlock(PLATFORM_LOCK_I2C);
    AoMeter_logPair(&w, "bus_req", "bus_done");   /* I03: лише SL_WAIT_EVT=1 */
    return true;
}

void I2cBus_PrintDiag(void)
{
    ao_meter_t           w;
    i2cbus_stats_t       b;
    platform_i2c_stats_t p;

    if (!platform_os_lock(PLATFORM_LOCK_I2C, TBD_I2C_MUTEX_MS))
    {
        return;
    }
    w = l_wait;
    platform_os_unlock(PLATFORM_LOCK_I2C);
    I2cBus_stats(&b);
    Platform_I2cStats(&p);

    printf("DIAG name=i2cbus req=%lu err=%lu nack=%lu rejected=%lu faults=%lu wait_avg_us=%lu "
           "wait_max_us=%lu lock_timeouts=%lu wait_n=%lu\r\n",
           (unsigned long)b.requests, (unsigned long)b.errors, (unsigned long)b.nacks,
           (unsigned long)b.rejected, (unsigned long)b.faults,
           (unsigned long)((w.count != 0U) ? (w.sum_us / w.count) : 0U), (unsigned long)w.max_us,
           (unsigned long)p.lock_timeouts, (unsigned long)w.count);
}
