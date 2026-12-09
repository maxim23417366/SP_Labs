# Умови прогону S1 (простій, 10.5 хв)

| Параметр | Значення |
|---|---|
| Початок запису (UTC) | 2026-12-09T14:33:39 — `!RESET` (st-flash --reset) |
| STATS / MEM (UTC) | 14:44:20 / 14:44:21 (`STATS_BEGIN … t_us=639061291` — 639 с після старту, протокол — 630 с) |
| Прошивка | main `firmware/build/firmware.bin`, `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1); навантаження UART немає |
| Стан | UNLOCKED після скидання, двері закриті (`DOOR_CLOSED`), людей біля PIR немає |
| Дії | жодних; наприкінці `STATS`, `MEM` |
| Виконав | Непорожній, стенд I01 |
