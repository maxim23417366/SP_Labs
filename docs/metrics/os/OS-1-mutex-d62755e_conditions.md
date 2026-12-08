# Умови прогону OS-1-mutex-d62755e

| Параметр | Значення |
|---|---|
| Прогін | OS-1-mutex-d62755e |
| Початок запису (UTC) | 2026-12-07T22:35:20 |
| Кінець запису (UTC) | 2026-12-07T22:36:58 |
| Прошивка | `E:\SP_Labs\os_d62755e\OS-1-mutex.bin` (git=d62755e) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-1-mutex-d62755e_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-1-mutex-d62755e_bridge_log.txt` |
| Дії на стенді | без дій (сценарій автономний: holder 10× тримає mSpi, hog 300 мс/с); аналізатор PB0 → D3/CH4 (hog; фактично на CH4, не CH3), CH6→PB12 (D5, holder) 1 МГц 20 с; наприкінці TASKS, STATS, MEM, DIAG; прошивка main d62755e |
| Виконав | Непорожній, стенд I01 |
