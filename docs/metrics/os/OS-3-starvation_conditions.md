# Умови прогону OS-3-starvation

| Параметр | Значення |
|---|---|
| Прогін | OS-3-starvation |
| Початок запису (UTC) | 2026-12-04T15:52:31 |
| Кінець запису (UTC) | 2026-12-04T15:54:08 |
| Прошивка | `C:\Users\maxn2\Downloads\scenarii\OS-3-starvation.bin` (git=745fba5) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=745fba5,cpu_hz=` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-3-starvation_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-3-starvation_bridge_log.txt` |
| Дії на стенді | ~35 с після старту — B1 (оператор) і PING 1 (через bridge); після вікна ~30 с — TASKS, STATS, MEM, DIAG |
| Виконав | Непорожній, стенд I01 |
