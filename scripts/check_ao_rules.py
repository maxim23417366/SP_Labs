#!/usr/bin/env python3
"""ЛР5: правила активних об'єктів у firmware/App (методичка §4.4).

Запуск з кореня репозиторію: make ao-check (у Docker) або python3 scripts/check_ao_rules.py

Активний об'єкт не блокується і не бачить FreeRTOS, тому в App/ заборонені:
  * xSemaphore, xQueue, vTaskDelay, TaskNotify, EventGroup, xTimer — крім bsp.c і main.c;
  * HAL_Delay — в усіх файлах.

Відмінності від grep з методички: слова в коментарях не рахуються, а заголовки (.h)
перевіряються теж. Виклики через обгортки інших шарів (наприклад, Platform_DelayMs)
ця перевірка не бачить — їх дивляться на рев'ю.

Знахідка — помилка або рядок з поясненням у scripts/ao_rules_exceptions.txt.
"""
import argparse
import os
import re
import sys

RTOS_API = re.compile(r"\w*(?:xSemaphore|xQueue|vTaskDelay|TaskNotify|EventGroup|xTimer)\w*")
HAL_API = re.compile(r"\w*HAL_Delay\w*")
RTOS_ALLOWED_FILES = ("bsp.c", "main.c")

# Рядки й символьні літерали — щоб «//» чи «/*» усередині них не вважались коментарем
TOKEN = re.compile(r'//(?:\\\r?\n|[^\n])*|/\*.*?(?:\*/|\Z)|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
                   re.S)


def strip_comments(text):
    """Прибирає коментарі C, зберігаючи нумерацію рядків."""
    def repl(m):
        s = m.group(0)
        return " " + "\n" * s.count("\n") if s.startswith("/") else s
    return TOKEN.sub(repl, text)


def find_hits(app_dir):
    """[(файл від app_dir, номер рядка, функція, рядок коду)]"""
    hits = []
    for root, dirs, files in os.walk(app_dir):
        dirs.sort()
        for name in sorted(files):
            if not name.endswith((".c", ".h")):
                continue
            path = os.path.join(root, name)
            rel = os.path.relpath(path, app_dir).replace(os.sep, "/")
            with open(path, encoding="utf-8", errors="replace") as f:
                code = strip_comments(f.read())
            rules = [HAL_API] if name in RTOS_ALLOWED_FILES else [RTOS_API, HAL_API]
            for no, line in enumerate(code.split("\n"), 1):
                for rule in rules:
                    hits += [(rel, no, m.group(0), line.strip()) for m in rule.finditer(line)]
    return hits


def load_exceptions(path):
    """({(файл, функція): причина}, [помилки формату])"""
    exceptions, errors = {}, []
    with open(path, encoding="utf-8") as f:
        for no, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|", 2)]
            if len(parts) != 3 or not all(parts):
                errors.append("%s:%d: треба «файл | функція | причина»" % (path, no))
                continue
            exceptions[(parts[0], parts[1])] = parts[2]
    return exceptions, errors


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description="Правила активних об'єктів у firmware/App (§4.4)")
    ap.add_argument("--app", default="firmware/App")
    ap.add_argument("--exceptions", default=os.path.join(here, "ao_rules_exceptions.txt"))
    args = ap.parse_args(argv)

    if not os.path.isdir(args.app):
        print("ao-check: FAIL — немає каталогу %s (запускайте з кореня репозиторію)" % args.app)
        return 1

    exceptions, errors = load_exceptions(args.exceptions)
    used, bad = set(), 0
    for rel, no, api, line in find_hits(args.app):
        key = (rel, api)
        if key in exceptions:
            used.add(key)
            print("ao-check: WARN — виняток %s/%s:%d %s: %s"
                  % (args.app, rel, no, api, exceptions[key]))
        else:
            bad += 1
            print("ao-check: FAIL — %s/%s:%d %s: %s" % (args.app, rel, no, api, line))
    for rel, api in sorted(set(exceptions) - used):
        errors.append("виняток «%s | %s» зайвий: у коді такого виклику немає" % (rel, api))
    for e in errors:
        print("ao-check: FAIL — %s" % e)

    if bad or errors:
        print("ao-check: виправте (часові події, події до AO-власника) або поясніть у %s"
              % os.path.relpath(args.exceptions))
        return 1
    print("ao-check: PASS — у %s немає API синхронізації і затримок FreeRTOS та HAL_Delay "
          "(винятків: %d)" % (args.app, len(used)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
