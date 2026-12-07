# Умови прогону OS-1-sem-d62755e

| Параметр | Значення |
|---|---|
| Прогін | OS-1-sem-d62755e |
| Початок запису (UTC) | 2026-12-07T22:39:17 |
| Кінець запису (UTC) | 2026-12-07T22:41:06 |
| Прошивка | `E:\SP_Labs\os_d62755e\OS-1-sem.bin` (git=d62755e) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-1-sem-d62755e_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-1-sem-d62755e_bridge_log.txt` |
| Дії на стенді | OS-1 variant B (binary semaphore), autonomous; analyzer D3=PB0 hog, D5=PB12 holder; capture OS-1-sem.sr |
| Виконав | Непорожній, стенд I01 |
