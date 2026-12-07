# Умови прогону OS-2-check2-b8a294c

| Параметр | Значення |
|---|---|
| Прогін | OS-2-check2-b8a294c |
| Початок запису (UTC) | 2026-12-05T14:18:00 |
| Кінець запису (UTC) | 2026-12-05T14:20:42 |
| Прошивка | `C:\Users\maxn2\Downloads\scenarii\OS-2-check2.bin` (git=b8a294c) |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=L�BUILD,fw=SmartLock,lab=LR3,git=b8a294c,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1): прошивка st-flash через `!FLASH`, далі запис; наприкінці STATS, MEM, DIAG |
| Сирий лог | `OS-2-check2-b8a294c_uart_raw.txt` (без службових рядків bridge); з позначками часу bridge — `OS-2-check2-b8a294c_bridge_log.txt` |
| Дії на стенді | нічого (UNLOCKED), 2.5 хв; прошивка b8a294c, make build OS_SCENARIO=2 OS_VARIANT=A (E:\SP_Labs\os2_b8a294c\OS-2-check2.bin) |
| Виконав | Непорожній, стенд I01 |
