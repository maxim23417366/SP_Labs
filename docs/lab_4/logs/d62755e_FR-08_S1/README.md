# Прошивка main d62755e — прогін FR-08 (читання кадру з Flash) і S1 (простій)

Стенд I01, 2026-12-09, виконав Непорожній. Прошивка: `firmware/build/firmware.bin`, `git=d62755e` (у кожному лозі — рядок BUILD / STATS_BEGIN).

| Пункт | Файли | Результат |
|---|---|---|
| **FR-08**: тривога → кадр у W25Q64 → `CAM LOAD` | `FR-08_*`, `frame_664_uart.txt`, `frame_664.png` | **PASS.** LOCKED, 1 прохід перед PIR → `MOTION` (event 3301) → `PHOTO arg=664` (`cap=ok`, запис 874 мс) → `CAM LOAD 664` → `CAM,load,frame=664,status=ok,event=3301,w=160,h=120,len=38400,crc=0x70771FE6`; `CAM EXPORT` → `frame_decode`: CRC32 `70771FE6` збігся |
| **S1**: простій 10.5 хв, UNLOCKED | `S1_*` | **PASS.** Старт після `!RESET`: `RESULT: ALL OK`, `LOG,MOUNT valid=1896 damaged=0`. За 639 с: JITTER security −2…+2 мкс, env −3…+4 мкс, missed=0; LOAD середнє 10 % (піки 34/21 % — лише під час виводу STATS/MEM); 323 ENV, dht_err=0, bmp_err=0; pir_trig=0, TAMPER=0; UART rx_overrun=0; журнал unsaved=0 dropped=0; OSHEAP free=4096 (min 4096); стеки задач із запасом (мін. free — fsm 408 Б) |

Порівняння з S1-rtos (71fc281, `../S1-rtos_*`): JITTER security −1…+2 / env −3…+3 мкс, LOAD 10 %, 319 ENV — у межах розкиду, регресій немає.
