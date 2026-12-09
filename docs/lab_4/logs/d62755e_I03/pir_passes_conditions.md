# Умови прогону I03 pir_passes

| Параметр | Значення |
|---|---|
| Початок запису (UTC) | 2026-12-09T15:27:31 |
| Кінець запису (UTC) | 2026-12-09T15:30:43 |
| Прошивка | main `firmware/build/firmware.bin` (git=d62755e), без змін |
| Рядок BUILD | `BUILD,fw=SmartLock,lab=LR3,git=d62755e,cpu_hz=96000000,loop=freertos` |
| Запис | serial_bridge.py (WSL, /dev/ttyACM0 115200 8N1); наприкінці STATS |
| Пороги | TBD_TAMPER_THRESHOLD_MG=200, TBD_TAMPER_MIN_INTERVAL_MS=1000, TBD_PIR_MIN_INTERVAL_MS=8000 |
| Дії на стенді | LOCKED (після перевірки 1); 30 с без руху; 10 проходів перед PIR з інтервалом ≥ 15 с, назад — поза полем зору; 30 с без руху наприкінці; PIR: Tx мінімальний час утримання, розвернуто від оператора |
| Виконав | Непорожній, стенд I01 |
