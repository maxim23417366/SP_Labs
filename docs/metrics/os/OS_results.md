# Сценарії ОС (os-scenarios.md §1) — результати

Стенд I01; виконав Непорожній. Таблиця відповідає зарахованим прогонам у `docs/lab_4/bench-runs.md` (там дати, тривалість, дії).
Логи: `<прогін>_uart_raw.txt`, `_conditions.md`, `_bridge_log.txt` (serial_bridge) або `_uart_ts.txt` (uart_capture.py, лише OS-6).
Перші прогони OS-1 / OS-2 / OS-4 / OS-5 на 745fba5 замінено і їх логи видалено (див. bench-runs.md, «Не зараховані прогони»).

| Сценарій | Лог | Прошивка | Результат | Ключові числа |
|---|---|---|---|---|
| OS-1 м'ютекс | OS-1-mutex-d62755e, `OS-1-mutex.sr` | d62755e | PASS | очікування mSpi (probe, prio 3) min/avg/max 819 / 830 / 869 мс; утримання 918 / 925 / 961 мс (n=10); TASKS holder 10.9 %, hog 21.6 %, probe 0.0 % |
| OS-1 семафор | OS-1-sem-d62755e, `OS-1-sem.sr` | d62755e | PASS — інверсія відтворена | очікування 856 / 1197 / 1432 мс; утримання 940 / 1288 / 1524 мс — +1 або +2 сплески hog (≈ 300 мс); TASKS hog 24.2 %, holder 6.6 %, probe 0.0 % |
| OS-2 check2 | OS-2-check2-b8a294c | b8a294c | PASS | `OS2 env_stack_words=102 check=2` → ≈ 2 с → `FATAL stack_overflow task=env`; далі плата не відповідає |
| OS-2 check0 | OS-2-check0-b8a294c | b8a294c | PASS (поведінку записано) | `check=0` → ≈ 2 с плата замовкла без повідомлення і без перезапуску |
| OS-3 голодування | OS-3-starvation | 745fba5 | PASS | busy 30.01–40.01 с; PING у вікні → PONG на 40.018 с; UART мовчить 10 с; JITTER env max 10.013 с missed=1; TASKS busy 12.2 %; LOCKED на 22.6 с замість 15 с (перехід припав на вікно) |
| OS-4 без очікування | OS-4-nowait-d62755e | d62755e | PASS (зауваження) | OSQ sent=5000 received=1008 dropped=3992, 5.00 с; EVQ dropped=0 — лічильник не рахує генератор |
| OS-4 з тайм-аутом | OS-4-timeout-d62755e | d62755e | PASS | OSQ sent=5000 received=5000 dropped=0, потік 24.96 с (≈ 200 Гц замість 1000) |
| OS-5 heap | OS-5-heap-d62755e, OS-5-heap-d62755e-r2 | d62755e | PASS (двічі) | `OSHEAP free=1024 total=1024` → `OS5 alloc bytes=2048` → `FATAL malloc_failed free=1008`; після хука плата не відповідає |
| OS-6 тік 1000 | OS-6-tick1000, `OS-6-tick1000.sr` | 745fba5 | PASS | див. нижче |
| OS-6 тік 100 | OS-6-tick100, `OS-6-tick100.sr` | 745fba5 | PASS | див. нижче |

OS-1: різниця між варіантами видна й на аналізаторі (D3 = PB0 hog, D5 = PB12 holder): з м'ютексом holder успадковує
пріоритет — утримання ≈ 920–930 мс, а сплеск hog розтягується до 860 мс; із семафором hog витісняє holder — утримання
≈ 1230 мс, усередині рівно один сплеск hog 300 мс.

## OS-6: 1000 Гц проти 100 Гц (S3, 11 хв, UART 20 Гц, LOCKED)

| Метрика | tick1000 | tick100 |
|---|---|---|
| Тік на аналізаторі (PB0, перемикання на кожному тіку) | 999.995 мкс, p1/p99 998.5/1001.5, 3 відхилення > 10 мкс (max +105) з 1666; запис 1.7 с без подій | 9999.94 мкс, p1/p99 8851/11149, 116 відхилень > 50 мкс (до ±1.7 мс) з 1999; запис 20 с із подіями |
| JITTER security (період 20 мс) | −18.4 / +19.9 мс, missed=0 | −10.2 / +11.7 мс, missed=0 |
| JITTER env (2 с) | −1.08 / +1.20 с | −1.93 / +1.24 с |
| btn_b1_lat max | 12 мкс (n=33) | 14 мкс (n=55) |
| IDLE у TASKS | 49.4 % | 55.7 % |
| LOAD pct середній | 45.5 | 45.0 |
| FR-03 (LOCK_ACTIVATED → LOCKED) | 15000 мс | 15000 мс |
| Зйомки (camera n / avg / max) | 52 / 2.09 / 3.32 с | 20 / 1.98 / 3.21 с |
| Запис кадру у Flash (flash_frame) | n=0 — кадри short_frame | n=0 — кадри short_frame |
| Події | 55 TAMPER, 54 PHOTO_ERR | 6 MOTION, 14 TAMPER, 20 PHOTO_ERR |
| UART | 13200 команд, PONG 11536 із ≈ 11616 PING, rx_overrun=0 | 13009 команд, PONG 11366 із ≈ 11449 PING, rx_overrun=0 |
| journal | unsaved=0 dropped=0 | unsaved=0 dropped=0 |

Обмеження порівняння: у tick1000 зйомок у 2.6 раза більше (52 проти 20) — тому IDLE нижча не лише через тік;
записи аналізатора різні (1.7 с без подій проти 20 с із подіями). Тривалість запису кадру не виміряна:
у збірках `745fba5` камера дає short_frame / vsync_timeout (регресія FR-07, як на main b153f2c).

### Звідки «гуляє» тік у tick100

Усі 116 відхилень фронтів PB0 > 50 мкс у `OS-6-tick100.sr` лежать **усередині вікон зйомки кадру**
(`PROBE_CAMERA`, PB2 → D4 високий: 2.86–4.92 с і 9.67–11.42 с): пари «−1.6 мс / +1.6 мс» приблизно кожні 50 мс.
Поза зйомками тік рівний. Отже, захоплення кадру DVP на час рядків маскує переривання (або тримає SysTick
нижчим пріоритетом), і хук тіку запізнюється до ≈ 1.7 мс; це ж пояснює JITTER security до ±10–20 мс.
Запис tick1000 (1.7 с) зйомку не охопив — для порівняння треба повторити його під час `CAM TEST`.

## Після сценаріїв 745fba5 (OS-3, OS-6) — звичайна прошивка main b153f2c

Лог: `OS_after_main_b153f2c_bridge_log.txt`.
* `BUILD,…,git=b153f2c,…,loop=freertos`.
* Журнал (`d`): `LOG,SUMMARY,valid=1838,damaged=1,…,order=ok` — єдиний пошкоджений запис `0x00BCA0` (boot 96)
  був і до сценаріїв (K03 / FR-08); нових пошкоджень сценарії не додали.
* B1: `btn_b1_press → btn_b1_handled` 29 мкс, `LOCK_ACTIVATED` → `LOCKED` 15000 мс.
  Реакцію на B1 саме у збірці OS-4 після потоку не перевірено (B1 під час прогонів OS-4 не натискали).

## OS-2 — подробиці (збірки b8a294c, H05: стек env 102 слова = 408 Б), 2026-12-05

| Лог | Результат |
|---|---|
| OS-2-check2-b8a294c (`make build OS_SCENARIO=2 OS_VARIANT=A`) | **PASS** — `OS2 env_stack_words=102 check=2`, DHT11 OK; через ≈ 2 с `FATAL stack_overflow task=env`; далі система стоїть, STATS/MEM/DIAG без відповіді |
| OS-2-check0-b8a294c (`OS_VARIANT=B`) | **PASS (поведінку записано)** — `check=0`, DHT11 OK; через ≈ 2 с плата замовкла без жодного повідомлення: ні ENV, ні LOAD, ні відповіді на команди 2.5 хв, перезапуску немає |
| OS-2_after_main_71fc281_bridge_log.txt | після сценарію — main 71fc281: `LOG,SUMMARY valid=1809 damaged=1 order=ok` — `damaged` не зріс (єдиний — старий 0x00BCA0) |

Прошивки: `E:\SP_Labs\os2_b8a294c\OS-2-check2.bin`, `OS-2-check0.bin` (git=b8a294c).

## Після сценаріїв d62755e

`OS-5_after_main_d62755e_bridge_log.txt`, `OS-5_r2_after_main_d62755e_bridge_log.txt` — повернення на main d62755e після OS-5.
Після OS-1 / OS-4 (2026-12-07) прошито main d62755e: `LOG,MOUNT valid=1822 damaged=1` — нових пошкоджень немає (деталі в bench-runs.md).
