# OS-5 (вичерпання heap ОС) на main d62755e — стенд I01, 2026-12-06, Непорожній

Прошивка: `make build OS_SCENARIO=5` на `main` `d62755e` (після злиття #93 і #95), прошито через serial_bridge `!FLASH`.
Дії: нічого (UNLOCKED), 1 хв, потім STATS / MEM / DIAG.

| Прогін | OSHEAP до виділення | Виділення | Хук | Після хука |
|---|---|---|---|---|
| OS-5-heap-d62755e | free=1024 min_ever_free=1024 total=1024 | OS5 alloc bytes=2048 | FATAL malloc_failed free=1008 | зупинка, команди без відповіді |
| OS-5-heap-d62755e-r2 | free=1024 min_ever_free=1024 total=1024 | OS5 alloc bytes=2048 | FATAL malloc_failed free=1008 | те саме |

Для порівняння, до #93 (745fba5, 2026-12-04): `OSHEAP free=0 min_ever_free=0 total=1024`.
Висновок: PASS — хук спрацьовує, OSHEAP пояснює причину (вільно 1008 < запит 2048).

Після кожного прогону — звичайна main d62755e: `OS-5_after_main_d62755e_bridge_log.txt`, `OS-5_r2_after_main_d62755e_bridge_log.txt`
(MEM → OSHEAP free=4096, heap unused; LOG,MOUNT без нових пошкоджень).
Перший прогін — DHT11 на стенді не відповідав (ST,DHT11,FAIL), на OS-5 не впливає; r2 — після ремонту дротів, self-test без помилок.
