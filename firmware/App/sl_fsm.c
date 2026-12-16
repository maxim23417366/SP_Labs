/**
  ******************************************************************************
  * @file    sl_fsm.c
  * @brief   Назви станів FSM SmartLock (sl_fsm.h). ЛР3–ЛР4: тут була вся FSM; у ЛР5 (K03, K06)
  *          машину станів виконує AO Lock (App/ao/ao_lock.c), а лишилися назви для рядків
  *          DIAG name=fsm і LOCK,….
  ******************************************************************************
  */
#include "sl_fsm.h"

const char *SmartLock_FsmStateName(sl_state_t state)
{
    static const char *const names[SL_STATE_COUNT] = { "UNLOCKED", "EXIT_DELAY", "LOCKED" };

    return ((unsigned)state < (unsigned)SL_STATE_COUNT) ? names[state] : "?";
}
