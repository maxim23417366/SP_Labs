# Метрики складності (автоматично, `scripts/complexity.py`)

| Метрика | `lab3 (fa33f85)` | `lab4 (c273ed1)` | `main (49b8e66)` |
| :--- | ---: | ---: | ---: |
| підхід (за кодом) | super loop | FreeRTOS | QP/C |
| файлів `*.c` / `*.h` у `firmware/App` | 51 | 56 | 81 |
| рядків коду (без порожніх і коментарів) | 5507 | 6610 | 10105 |
| рядків коментарів | 1592 | 2060 | 2534 |
| фізичних рядків | 8188 | 9948 | 14404 |
| станів / переходів (QP/C — діаграми; ЛР3–ЛР4 — явні `enum *state_t`) | 3 / 4 | 3 / 4 | 46 / 85 |
| `Q_TRAN(` у коді AO (з початковими) | — | — | 91 |
| викликів API синхронізації ОС у `firmware/App` | 0 | 0 | 0 |
| замків прикладного шару через шов `app_os.h` | 0 | 1 | 0 |
| м'ютексів і семафорів, створених у власному коді | 0 | 4 | 4 |
| функцій у контексті переривань | 18 | 25 | 31 |
| глобальних змінних, що змінюються в перериваннях | 11 | 14 | 20 |
| спільних змінних між контекстами (усі / без вимірювальних) | 10 / 7 | 71 / 24 | 27 / 11 |

## `lab3 (fa33f85)` (super loop)

Автомати (станів / переходів без початкових):

* `sl_state_t` — 3 / 4

Синхронізація: немає.

Спільні змінні (контексти: `ISR`, `loop`, `task <ім'я>`, `AO <ім'я>`; «вимір» — лічильник або лише друк підсумку):

| Змінна | Файл | Читають | Пишуть | Вимір |
| :--- | :--- | :--- | :--- | :---: |
| `cycles_per_us` | `firmware/Platform/platform_io.c` | ISR, loop | loop | так |
| `ev_overruns` | `firmware/Platform/platform_io.c` | ISR, loop | ISR | так |
| `ev_pending` | `firmware/Platform/platform_io.c` | ISR, loop | ISR, loop |  |
| `ev_t` | `firmware/Platform/platform_io.c` | ISR, loop | ISR |  |
| `key_head` | `firmware/Platform/platform_io.c` | ISR, loop | ISR |  |
| `key_lost` | `firmware/Platform/platform_io.c` | ISR, loop | ISR | так |
| `key_min_ms` | `firmware/Platform/platform_io.c` | ISR, loop | loop |  |
| `key_q` | `firmware/Platform/platform_io.c` | ISR, loop | ISR |  |
| `key_tail` | `firmware/Platform/platform_io.c` | ISR, loop | loop |  |
| `s_halves` | `firmware/Platform/uart_rx.c` | ISR, loop | ISR, loop |  |

Змінні, які змінюються в перериваннях:

| Змінна | Файл | Хто змінює |
| :--- | :--- | :--- |
| `ev_overruns` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_pending` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_t` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `key_down` | `firmware/Platform/platform_io.c` | `key_edge` |
| `key_down_cyc` | `firmware/Platform/platform_io.c` | `key_edge` |
| `key_down_ms` | `firmware/Platform/platform_io.c` | `key_edge` |
| `key_head` | `firmware/Platform/platform_io.c` | `key_edge` |
| `key_lost` | `firmware/Platform/platform_io.c` | `key_edge` |
| `key_q` | `firmware/Platform/platform_io.c` | `key_edge` |
| `vsync_count` | `firmware/Platform/platform_io.c` | `HAL_GPIO_EXTI_Callback` |
| `s_halves` | `firmware/Platform/uart_rx.c` | `UART_RX_DMA_IRQHandler` |

Корені контексту переривань: `BusFault_Handler`, `DebugMon_Handler`, `EXTI0_IRQHandler`, `EXTI15_10_IRQHandler`, `EXTI1_IRQHandler`, `EXTI4_IRQHandler`, `EXTI9_5_IRQHandler`, `HAL_GPIO_EXTI_Callback`, `HardFault_Handler`, `MemManage_Handler`, `NMI_Handler`, `PendSV_Handler`, `SVC_Handler`, `SysTick_Handler`, `UART_RX_DMA_IRQHandler`, `UsageFault_Handler`.

## `lab4 (c273ed1)` (FreeRTOS)

Автомати (станів / переходів без початкових):

* `sl_state_t` — 3 / 4

Синхронізація: Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_I2C`, Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_SPI`, Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_UART_TX`, Binary — `firmware/Platform/uart_os.c: uart_os_putc()`; через шов `app_os.h`: mLog (App_LogLock).

Спільні змінні (контексти: `ISR`, `loop`, `task <ім'я>`, `AO <ім'я>`; «вимір» — лічильник або лише друк підсумку):

| Змінна | Файл | Читають | Пишуть | Вимір |
| :--- | :--- | :--- | :--- | :---: |
| `app_devices` | `firmware/App/app.c` | task security, task cmd, task env | task cmd |  |
| `s_mem_arena` | `firmware/App/app_tasks.c` | task cmd, task logger | task cmd, task logger |  |
| `s_mem_stack` | `firmware/App/app_tasks.c` | task cmd, task logger | task cmd, task logger |  |
| `s_busy` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_frame` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd | так |
| `s_frame_bytes` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_frame_event` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_frame_h` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_frame_skip` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_frame_w` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_init_ms` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_ready` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_skip` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd | так |
| `s_unguarded` | `firmware/App/cam_test.c` | task cmd, task camera | task cmd, task camera | так |
| `s_defer_counted` | `firmware/App/camera.c` | task fsm, task camera | task fsm, task camera |  |
| `s_req` | `firmware/App/camera.c` | task fsm, task cmd, task logger, task camera | task fsm, task camera |  |
| `s_stats` | `firmware/App/camera.c` | task fsm, task cmd, task camera | task fsm, task camera | так |
| `s_stats` | `firmware/App/capture_gate.c` | task cmd, task storage, task env, task logger, task camera | task cmd, task camera | так |
| `s_count` | `firmware/App/event_queue.c` | task buttons, task security, task fsm, task cmd, task env | task buttons, task security, task fsm, task env |  |
| `s_dropped` | `firmware/App/event_queue.c` | task buttons, task security, task cmd, task env | task buttons, task security, task cmd, task env | так |
| `s_head` | `firmware/App/event_queue.c` | task buttons, task security, task env | task buttons, task security, task env |  |
| `s_max_depth` | `firmware/App/event_queue.c` | task buttons, task security, task cmd, task env | task buttons, task security, task cmd, task env | так |
| `s_posted` | `firmware/App/event_queue.c` | task buttons, task security, task cmd, task env | task buttons, task security, task cmd, task env | так |
| `s_q` | `firmware/App/event_queue.c` | task buttons, task security, task fsm, task env | task buttons, task security, task env |  |
| `s_count` | `firmware/App/evt.c` | task buttons, task security, task fsm, task cmd, task logger, task camera | task buttons, task security, task fsm, task cmd, task logger, task camera | так |
| `s_dropped` | `firmware/App/evt.c` | task buttons, task security, task fsm, task cmd, task logger, task camera | task buttons, task security, task fsm, task cmd, task logger, task camera | так |
| `s_head` | `firmware/App/evt.c` | task buttons, task security, task fsm, task cmd, task logger, task camera | task buttons, task security, task fsm, task cmd, task logger, task camera | так |
| `s_ring` | `firmware/App/evt.c` | task buttons, task security, task fsm, task cmd, task logger, task camera | task buttons, task security, task fsm, task cmd, task logger, task camera | так |
| `s_busy` | `firmware/App/frame_export.c` | task fsm, task cmd, task logger, task camera | task cmd, task logger |  |
| `s_crc` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd | так |
| `s_data` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd | так |
| `s_event` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd | так |
| `s_len` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd | так |
| `s_lines` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd, task logger |  |
| `s_off` | `firmware/App/frame_export.c` | task cmd, task logger | task cmd, task logger |  |
| `s_last_cycles` | `firmware/App/perf.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | так |
| `s_total_cycles` | `firmware/App/perf.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | так |
| `s_busy_cycles` | `firmware/App/sched.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | так |
| `s_cpu_last_pm` | `firmware/App/sched.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | так |
| `s_tasks` | `firmware/App/sched.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task cmd | так |
| `s_window_start` | `firmware/App/sched.c` | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | task buttons, task security, task fsm, task cmd, task storage, task env, task logger, task camera | так |
| `s_b` | `firmware/App/sl_buttons.c` | task buttons, task cmd | task buttons | так |
| `s_slot` | `firmware/App/sl_camera_link.c` | task fsm, task cmd, task camera | task fsm |  |
| `s_stats` | `firmware/App/sl_camera_link.c` | task fsm, task cmd, task camera | task fsm, task camera | так |
| `env` | `firmware/App/sl_env.c` | task cmd, task env | task env | так |
| `s_fsm` | `firmware/App/sl_fsm.c` | task fsm, task cmd | task fsm | так |
| `s_count` | `firmware/App/sl_journal.c` | task fsm, task cmd, task storage, task camera | task fsm, task storage, task camera |  |
| `s_dropped` | `firmware/App/sl_journal.c` | task fsm, task cmd, task camera | task fsm, task camera | так |
| `s_head` | `firmware/App/sl_journal.c` | task fsm, task camera | task fsm, task camera |  |
| `s_last_seq` | `firmware/App/sl_journal.c` | task fsm, task cmd, task camera | task fsm, task cmd, task camera |  |
| `s_max_depth` | `firmware/App/sl_journal.c` | task fsm, task cmd, task camera | task fsm, task camera | так |
| `s_stored` | `firmware/App/sl_journal.c` | task cmd, task storage | task storage | так |
| `s_unsaved` | `firmware/App/sl_journal.c` | task cmd, task storage | task storage | так |
| `s` | `firmware/App/sl_security.c` | task security, task cmd | task security | так |
| `s_servo_moved` | `firmware/App/sl_security.c` | task security, task fsm | task fsm |  |
| `s_servo_ms` | `firmware/App/sl_security.c` | task security, task fsm | task fsm |  |
| `s_window` | `firmware/Platform/camera_dvp.c` | task cmd, task env, task camera | task cmd, task camera |  |
| `s_burst` | `firmware/Platform/key_edges.c` | ISR, task cmd | ISR | так |
| `s_edges` | `firmware/Platform/key_edges.c` | ISR, task cmd | ISR | так |
| `s_head` | `firmware/Platform/key_edges.c` | ISR, task buttons | ISR |  |
| `s_lost` | `firmware/Platform/key_edges.c` | ISR, task cmd | ISR | так |
| `s_lost_app` | `firmware/Platform/key_edges.c` | task buttons, task cmd | task buttons | так |
| `s_ring` | `firmware/Platform/key_edges.c` | ISR, task buttons | ISR |  |
| `s_tail` | `firmware/Platform/key_edges.c` | ISR, task buttons | task buttons |  |
| `i2c_stats` | `firmware/Platform/platform_bus.c` | task cmd, task env | task cmd | так |
| `ev_overruns` | `firmware/Platform/platform_io.c` | ISR, task cmd | ISR | так |
| `ev_pending` | `firmware/Platform/platform_io.c` | ISR, task buttons, task security | ISR, task buttons, task security |  |
| `ev_t` | `firmware/Platform/platform_io.c` | ISR, task buttons, task security | ISR |  |
| `s_timeouts` | `firmware/Platform/platform_os.c` | task cmd, task env | task cmd | так |
| `s_rx_waiter` | `firmware/Platform/uart_os.c` | ISR, task cmd | task cmd |  |
| `s_halves` | `firmware/Platform/uart_rx.c` | ISR, task cmd | ISR | так |

Змінні, які змінюються в перериваннях:

| Змінна | Файл | Хто змінює |
| :--- | :--- | :--- |
| `s_burst` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_edges` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_head` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_lost` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_ring` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `ev_overruns` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_pending` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_t` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `vsync_count` | `firmware/Platform/platform_io.c` | `HAL_GPIO_EXTI_Callback` |
| `s_tx_waiting` | `firmware/Platform/uart_os.c` | `tx_wake_from_isr` |
| `s_halves` | `firmware/Platform/uart_rx.c` | `UART_RX_DMA_IRQHandler` |
| `s_tail` | `firmware/Platform/uart_tx.c` | `UartTx_Irq` |
| `s_rt_hi` | `firmware/Core/Src/app_rtos.c` | `vApplicationTickHook` |
| `s_rt_last` | `firmware/Core/Src/app_rtos.c` | `vApplicationTickHook` |

Корені контексту переривань: `BusFault_Handler`, `DebugMon_Handler`, `EXTI0_IRQHandler`, `EXTI15_10_IRQHandler`, `EXTI1_IRQHandler`, `EXTI4_IRQHandler`, `EXTI9_5_IRQHandler`, `HAL_GPIO_EXTI_Callback`, `HAL_TIM_PeriodElapsedCallback`, `HardFault_Handler`, `MemManage_Handler`, `NMI_Handler`, `TIM1_TRG_COM_TIM11_IRQHandler`, `UART_RX_DMA_IRQHandler`, `USART2_IRQHandler`, `UsageFault_Handler`, `vApplicationTickHook`.

## `main (49b8e66)` (QP/C)

Автомати (станів / переходів без початкових):

* `buttons` — 3 / 4
* `camera` — 12 / 34
* `console` — 3 / 4
* `env` — 6 / 13
* `flash` — 2 / 2
* `i2cbus` — 2 / 2
* `lock` — 8 / 8
* `security` — 4 / 6
* `storage` — 6 / 12
* початкових переходів на діаграмах: 14; `Q_TRAN(` у коді: 91

Синхронізація: Queue — `firmware/Core/Src/bus_bridge.c: BusBridge_Init()`, Queue — `firmware/Core/Src/storage_bridge.c: mailbox_init()`, Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_I2C`, Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_SPI`, Mutex — `firmware/Platform/platform_os.c: PLATFORM_LOCK_UART_TX`, Binary — `firmware/Platform/uart_os.c: uart_os_putc()`.

Спільні змінні (контексти: `ISR`, `loop`, `task <ім'я>`, `AO <ім'я>`; «вимір» — лічильник або лише друк підсумку):

| Змінна | Файл | Читають | Пишуть | Вимір |
| :--- | :--- | :--- | :--- | :---: |
| `s_running` | `firmware/App/ao/ao_lock.c` | AO buttons, AO lock, AO security | AO lock |  |
| `s_rejected` | `firmware/App/ao/ao_log.c` | AO console, AO env, AO flash, AO i2cbus, AO security, AO storage | AO console, AO env, AO flash, AO i2cbus, AO security, AO storage | так |
| `s_rejected` | `firmware/App/ao/ao_storage.c` | AO env, AO lock, AO storage | AO env, AO lock, AO storage | так |
| `s_depth` | `firmware/App/capture_gate.c` | AO camera, AO flash | AO camera |  |
| `s_count` | `firmware/App/event_queue.c` | AO buttons, AO lock, AO security | AO buttons, AO lock, AO security |  |
| `s_dropped` | `firmware/App/event_queue.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_head` | `firmware/App/event_queue.c` | AO buttons, AO security | AO buttons, AO security |  |
| `s_max_depth` | `firmware/App/event_queue.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_posted` | `firmware/App/event_queue.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_q` | `firmware/App/event_queue.c` | AO buttons, AO lock, AO security | AO buttons, AO security |  |
| `s_count` | `firmware/App/evt.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_dropped` | `firmware/App/evt.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_head` | `firmware/App/evt.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_ring` | `firmware/App/evt.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_last_cycles` | `firmware/App/perf.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_total_cycles` | `firmware/App/perf.c` | AO buttons, AO camera, AO console, AO lock, AO security | AO buttons, AO camera, AO console, AO lock, AO security | так |
| `s_busy_cycles` | `firmware/App/sched.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_cpu_last_pm` | `firmware/App/sched.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_window_start` | `firmware/App/sched.c` | AO buttons, AO security | AO buttons, AO security | так |
| `s_head` | `firmware/Platform/key_edges.c` | ISR, AO buttons | ISR |  |
| `s_ring` | `firmware/Platform/key_edges.c` | ISR, AO buttons | ISR |  |
| `s_tail` | `firmware/Platform/key_edges.c` | ISR, AO buttons | AO buttons |  |
| `ev_pending` | `firmware/Platform/platform_io.c` | ISR, AO buttons, AO security | ISR, AO buttons, AO security |  |
| `ev_t` | `firmware/Platform/platform_io.c` | ISR, AO buttons, AO security | ISR |  |
| `l_edgeQueued` | `firmware/Core/Src/bsp.c` | ISR, AO buttons, AO security | ISR, AO buttons, AO security |  |
| `s_defer` | `firmware/Core/Src/qp_metrics.c` | AO camera, AO console, AO flash, AO storage | AO camera, AO console, AO flash, AO storage | так |
| `s_deferN` | `firmware/Core/Src/qp_metrics.c` | AO camera, AO console, AO flash, AO storage | AO camera, AO console, AO flash, AO storage | так |

Змінні, які змінюються в перериваннях:

| Змінна | Файл | Хто змінює |
| :--- | :--- | :--- |
| `s_held` | `firmware/App/ao/ao_console.c` | `Console_rxFromISR` |
| `s_lines_held` | `firmware/App/ao/ao_console.c` | `Console_rxFromISR` |
| `s_burst` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_edges` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_head` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_lost` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `s_ring` | `firmware/Platform/key_edges.c` | `KeyEdges_Push` |
| `ev_overruns` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_pending` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `ev_t` | `firmware/Platform/platform_io.c` | `ev_mark` |
| `vsync_count` | `firmware/Platform/platform_io.c` | `HAL_GPIO_EXTI_Callback` |
| `s_tx_waiting` | `firmware/Platform/uart_os.c` | `tx_wake_from_isr` |
| `s_halves` | `firmware/Platform/uart_rx.c` | `UART_RX_DMA_IRQHandler` |
| `s_tail` | `firmware/Platform/uart_tx.c` | `UartTx_Irq` |
| `s_rt_hi` | `firmware/Core/Src/app_rtos.c` | `vApplicationTickHook` |
| `s_rt_last` | `firmware/Core/Src/app_rtos.c` | `vApplicationTickHook` |
| `BSP_ScnIsrNewNull` | `firmware/Core/Src/bsp.c` | `scn_button_evt` |
| `BSP_ScnIsrNewOk` | `firmware/Core/Src/bsp.c` | `scn_button_evt` |
| `l_edgeQueued` | `firmware/Core/Src/bsp.c` | `Platform_IrqWake` |
| `l_irqLost` | `firmware/Core/Src/bsp.c` | `Platform_IrqWake` |

Корені контексту переривань: `BusFault_Handler`, `DebugMon_Handler`, `EXTI0_IRQHandler`, `EXTI15_10_IRQHandler`, `EXTI1_IRQHandler`, `EXTI4_IRQHandler`, `EXTI9_5_IRQHandler`, `HAL_GPIO_EXTI_Callback`, `HAL_TIM_PeriodElapsedCallback`, `HardFault_Handler`, `MemManage_Handler`, `NMI_Handler`, `TIM1_TRG_COM_TIM11_IRQHandler`, `UART_RX_DMA_IRQHandler`, `USART2_IRQHandler`, `UsageFault_Handler`, `vApplicationTickHook`.
