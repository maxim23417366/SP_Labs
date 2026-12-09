# Умови прогону FR-08 (тривога → кадр у Flash → CAM LOAD)

| Параметр | Значення |
|---|---|
| Початок / кінець запису (UTC) | 2026-12-09T14:32:28 / 2026-12-09T14:33:39 |
| Прошивка | main `firmware/build/firmware.bin`, `STATS_BEGIN git=d62755e` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1) |
| Стан на початку | LOCKED (після вчорашніх прогонів I03) |
| Дії | 1 прохід перед PIR → MOTION; далі через bridge `CAM LOAD 664`, `CAM EXPORT` |
| Очікування | `CAM,load,…,status=ok,…,len=38400` |
| Виконав | Непорожній, стенд I01 |
