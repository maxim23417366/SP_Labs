# Умови прогону OS-5-heap-d62755e-r2

| Параметр | Значення |
|---|---|
| Прогін | OS-5-heap-d62755e-r2 |
| Початок запису (UTC) | 2026-12-06T20:11:12 |
| Кінець запису (UTC) | 2026-12-06T20:12:26 |
| Прошивка | `E:\SP_Labs\os5_d62755e\OS-5-heap.bin` (git=d62755e) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-5-heap-d62755e-r2_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-5-heap-d62755e-r2_bridge_log.txt` |
| Дії на стенді | нічого (UNLOCKED); 1 хв — STATS, MEM, DIAG; повторний прогін; прошивка main d62755e, make build OS_SCENARIO=5 |
| Виконав | Непорожній, стенд I01 |
