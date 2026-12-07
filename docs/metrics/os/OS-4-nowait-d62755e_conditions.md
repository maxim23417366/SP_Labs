# Умови прогону OS-4-nowait-d62755e

| Параметр | Значення |
|---|---|
| Прогін | OS-4-nowait-d62755e |
| Початок запису (UTC) | 2026-12-07T22:31:15 |
| Кінець запису (UTC) | 2026-12-07T22:32:14 |
| Прошивка | `E:\SP_Labs\os_d62755e\OS-4-nowait.bin` (git=d62755e) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-4-nowait-d62755e_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-4-nowait-d62755e_bridge_log.txt` |
| Дії на стенді | нічого (UNLOCKED); генератор сам через 10 с; ~40 с — TASKS, STATS, MEM, DIAG; прошивка main d62755e, make build OS_SCENARIO=4 |
| Виконав | Непорожній, стенд I01 |
