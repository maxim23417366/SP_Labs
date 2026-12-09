# Умови прогону I03 tamper_buttons

| Параметр | Значення |
|---|---|
| Початок запису (UTC) | 2026-12-09T15:24:47 |
| Кінець запису (UTC) | 2026-12-09T15:27:12 |
| Прошивка | main `firmware/build/firmware.bin` (git=d62755e), без змін |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1); наприкінці STATS |
| Пороги | TBD_TAMPER_THRESHOLD_MG=200, TBD_TAMPER_MIN_INTERVAL_MS=1000, TBD_PIR_MIN_INTERVAL_MS=8000 |
| Дії на стенді | B1 → LOCKED (15 с); 20 натискань лише B2/B3 ≈ раз на 1–2 с, звичайною силою; MPU-6050 закріплено окремо від макетки з кнопками; PIR розвернуто від оператора |
| Виконав | Непорожній, стенд I01 |
