/**
  ******************************************************************************
  * @file    storage_bridge.h
  * @brief   ЛР5 (H03): задачі ЛР4 користуються W25Q64 і журналом через AO Flash і Storage.
  *
  *          Тимчасовий місток, як bus_bridge.h: зникає в K06 разом із задачами ЛР4.
  *          AO шлють FLASH_REQ і LOG самі й цей файл не використовують.
  ******************************************************************************
  */
#ifndef STORAGE_BRIDGE_H
#define STORAGE_BRIDGE_H

/* Після старту AO Flash і Storage, до QF_run(). Відтоді app_devices.flash виконує обміни
 * через AO Flash, а SmartLock_LogEvent() і команди журналу — через AO Storage. */
void StorageBridge_Init(void);

#endif /* STORAGE_BRIDGE_H */
