/**
  ******************************************************************************
  * @file    console_bridge.h
  * @brief   ЛР5 (H04): USART2 належить AO Console, задачі ЛР4 користуються ним через неї.
  *
  *          Console_ctor() з портом прошивки, переривання USART2 / DMA і printf коду ЛР3–ЛР4,
  *          який ще викликають AO. Команди STATS, MEM, TASKS, QSTAT, VER — таблиця Console (K06).
  ******************************************************************************
  */
#ifndef CONSOLE_BRIDGE_H
#define CONSOLE_BRIDGE_H

/* Перед QActive_start(AO_Console) */
void ConsoleBridge_Ctor(void);

/* Після QActive_start(AO_Console), до QF_run(): переривання UART і printf — до Console */
void ConsoleBridge_Init(void);

#endif /* CONSOLE_BRIDGE_H */
