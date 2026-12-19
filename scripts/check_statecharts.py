#!/usr/bin/env python3
"""ЛР5: звірка діаграм станів docs/statecharts/*.puml з кодом активних об'єктів.

Запуск з кореня репозиторію: python3 scripts/check_statecharts.py

Діаграма вказує свій код рядком «' code: <файл.c> <Префікс>»: обробник стану
<Префікс>_<стан>. Для кожного AO перевіряється:
  * стани діаграми = обробники в коді, підстани — в тому самому суперстані (Q_SUPER);
  * переходи: кожна стрілка «стан --> стан» відповідає рівно одному Q_TRAN(, і навпаки;
    стрілок з [*] стільки, скільки Q_TRAN( у <Префікс>_initial; «[*] --> підстан» усередині
    блока суперстану — це його Q_INIT_SIG (перехід суперстан → підстан);
    Q_TRAN( у допоміжній функції «static QState f(…)» (не обробнику стану) належить кожному
    стану, чий обробник її викликає (раз на стан, хоч скільки викликів);
  * сигнали: у стані на діаграмі згадано ті самі сигнали, що в case …_SIG обробника;
    entry / exit — там, де в обробнику є Q_ENTRY_SIG / Q_EXIT_SIG;
  * біля кожного стану є note «ігнорує: …».
Діаграма послідовності має замість цього рядок «' sequence: …»: у ній звіряються лише імена
сигналів на стрілках — кожен має бути в enum Signals (firmware/App/ao.h).
Код лише для збірок сценаріїв (#if / #ifdef … QP_SCN_…, H06) у звірку не йде.
"""
import glob
import os
import re
import sys
from collections import Counter

RE_CODE = re.compile(r"^'\s*code:\s*(\S+)\s+(\w+)\s*$", re.M)
RE_SEQUENCE = re.compile(r"^'\s*sequence:", re.M)
RE_MESSAGE = re.compile(r"^\s*\w+\s*-+>\s*\w+\s*:\s*([A-Z][A-Z0-9_]+)", re.M)
RE_STATE = re.compile(r"^\s*state\s+(\w+)\s*(\{)?\s*$")
RE_ARROW = re.compile(r"^\s*(\[\*\]|\w+)\s*-+>\s*(\w+)\s*(?::\s*(.*))?$")
RE_INNER = re.compile(r"^\s*(\w+)\s*:\s*(.*)$")
RE_NOTE = re.compile(r"^\s*note\s+\w+\s+of\s+(\w+)\s*:\s*ігнорує:")
RE_SIGNALS = re.compile(r"^((?:[A-Z][A-Z0-9_]+)(?:\s*,\s*[A-Z][A-Z0-9_]+)*)")


def label_signals(label):
    m = RE_SIGNALS.match((label or "").strip())
    return {s.strip() for s in m.group(1).split(",")} if m else set()


def parse_puml(text):
    """{'states': {стан: суперстан|None}, 'arrows': Counter, 'initial': n, 'signals': {стан: set}, 'notes': set}"""
    d = {"states": {}, "arrows": Counter(), "initial": 0, "signals": {}, "notes": set()}
    stack = []
    for line in text.splitlines():
        if line.strip().startswith(("'", "@", "title", "hide")):
            continue
        m = RE_STATE.match(line)
        if m:
            d["states"][m.group(1)] = stack[-1] if stack else None
            d["signals"].setdefault(m.group(1), set())
            if m.group(2):
                stack.append(m.group(1))
            continue
        if line.strip() == "}" and stack:
            stack.pop()
            continue
        m = RE_NOTE.match(line)
        if m:
            d["notes"].add(m.group(1))
            continue
        m = RE_ARROW.match(line)
        if m:
            src, dst, label = m.groups()
            if src == "[*]" and stack:
                d["arrows"][(stack[-1], dst)] += 1   # початковий перехід суперстану (Q_INIT_SIG)
                d["signals"].setdefault(stack[-1], set()).add("Q_INIT")
            elif src == "[*]":
                d["initial"] += 1
            else:
                d["arrows"][(src, dst)] += 1
                d["signals"].setdefault(src, set()).update(label_signals(label))
            continue
        m = RE_INNER.match(line)
        if m:
            what = m.group(2).strip()
            found = {what.split()[0]} if what.split()[0] in ("entry", "exit") else label_signals(what)
            d["signals"].setdefault(m.group(1), set()).update(found)
    return d


def strip_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", " ", text, flags=re.S)


RE_PP = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")


def strip_scenarios(text):
    """Прибрати код, що є лише у збірках сценаріїв H06: гілки «#if / #ifdef … QP_SCN_…»
    (у звичайній прошивці QP_SCN_* не задані або 0). «#ifndef QP_SCN_…» — це значення
    за замовчуванням, його лишаємо. Діаграма описує звичайну прошивку."""
    out, stack = [], []          # гілка: "off" — лише сценарій, "on" — звичайна, "" — не сценарна
    for line in text.split("\n"):
        m = RE_PP.match(line)
        if m:
            kw, cond = m.groups()
            scn = "QP_SCN_" in cond
            if kw in ("if", "ifdef"):
                stack.append("off" if scn else "")
            elif kw == "ifndef":
                stack.append("on" if scn else "")
            elif kw == "elif" and stack and stack[-1]:
                stack[-1] = "off" if scn else "on"
            elif kw == "else" and stack and stack[-1]:
                stack[-1] = "on" if stack[-1] == "off" else "off"
            elif kw == "endif" and stack:
                stack.pop()
            out.append("")
            continue
        out.append("" if "off" in stack else line)
    return "\n".join(out)


def parse_code(text, prefix):
    """Те саме з коду: обробники static QState <prefix>_<стан>(…, QEvt const *e) {…}"""
    d = {"states": {}, "arrows": Counter(), "initial": 0, "signals": {}}
    text = strip_scenarios(strip_comments(text))
    tran = r"Q_TRAN\(\s*&%s_(\w+)\s*\)" % re.escape(prefix)
    helpers = {}
    for name, body in re.findall(r"^static QState (\w+)\([^)]*\)\s*\{(.*?)^\}", text, re.M | re.S):
        if not name.startswith(prefix + "_"):
            helpers[name] = body

    def helper_targets(body, seen):
        """Q_TRAN( допоміжних функцій, які викликає body (і ті, що викликають вони)"""
        out = []
        for h, hbody in helpers.items():
            if h not in seen and re.search(r"\b%s\s*\(" % h, body):
                seen.add(h)
                out += re.findall(tran, hbody) + helper_targets(hbody, seen)
        return out

    head = re.compile(r"^static QState %s_(\w+)\([^)]*\)\s*\{(.*?)^\}" % re.escape(prefix), re.M | re.S)
    for name, body in head.findall(text):
        targets = re.findall(tran, body) + helper_targets(body, set())
        if name == "initial":
            d["initial"] = len(targets)
            continue
        sup = re.findall(r"Q_SUPER\(\s*&(\w+)\s*\)", body)
        parent = sup[-1] if sup else "QHsm_top"
        d["states"][name] = None if parent == "QHsm_top" else parent[len(prefix) + 1:]
        for t in targets:
            d["arrows"][(name, t)] += 1
        sigs = set(re.findall(r"case\s+(\w+)_SIG\s*:", body))
        d["signals"][name] = {{"Q_ENTRY": "entry", "Q_EXIT": "exit"}.get(s, s) for s in sigs}
    return d


def compare(puml, code):
    errors = []
    for s in sorted(set(code["states"]) - set(puml["states"])):
        errors.append("стану %s немає на діаграмі" % s)
    for s in sorted(set(puml["states"]) - set(code["states"])):
        errors.append("стану %s немає в коді" % s)
    for s in sorted(set(puml["states"]) & set(code["states"])):
        if puml["states"][s] != code["states"][s]:
            errors.append("%s: суперстан на діаграмі %s, у коді %s"
                          % (s, puml["states"][s], code["states"][s]))
        missing = code["signals"][s] - puml["signals"].get(s, set())
        extra = puml["signals"].get(s, set()) - code["signals"][s]
        if missing:
            errors.append("%s: немає на діаграмі: %s" % (s, ", ".join(sorted(missing))))
        if extra:
            errors.append("%s: немає в коді: %s" % (s, ", ".join(sorted(extra))))
        if s not in puml["notes"]:
            errors.append("%s: немає note «ігнорує: …»" % s)
    for (a, b) in sorted(set(code["arrows"]) | set(puml["arrows"])):
        n_code, n_puml = code["arrows"][(a, b)], puml["arrows"][(a, b)]
        if n_code != n_puml:
            errors.append("%s --> %s: у коді %d Q_TRAN, на діаграмі %d" % (a, b, n_code, n_puml))
    if code["initial"] != puml["initial"]:
        errors.append("початкових переходів: у коді %d, на діаграмі %d" % (code["initial"], puml["initial"]))
    return errors


def check_sequence(text, ao_h):
    """Сигнали на стрілках діаграми послідовності, яких немає в enum Signals"""
    known = set(re.findall(r"\b([A-Z][A-Z0-9_]+)_SIG\b", strip_comments(ao_h)))
    used = set(RE_MESSAGE.findall(text))
    return used, ["немає в ao.h: %s" % s for s in sorted(used - known)]


def check_file(path, root="."):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    m = RE_CODE.search(text)
    if not m:
        return None, ["немає рядка «' code: <файл.c> <Префікс>»"]
    with open(os.path.join(root, m.group(1)), encoding="utf-8") as f:
        code = parse_code(f.read(), m.group(2))
    if not code["states"]:
        return code, ["у %s немає обробників %s_…" % m.groups()]
    return code, compare(parse_puml(text), code)


def main(root="."):
    files = sorted(glob.glob(os.path.join(root, "docs", "statecharts", "*.puml")))
    bad = 0
    for path in files:
        name = os.path.basename(path)
        with open(path, encoding="utf-8") as f:
            text = f.read()
        if RE_SEQUENCE.search(text):
            with open(os.path.join(root, "firmware", "App", "ao.h"), encoding="utf-8") as f:
                used, errors = check_sequence(text, f.read())
            if not errors:
                print("statecharts: OK   — %s: сигналів %d" % (name, len(used)))
            code = None
        else:
            code, errors = check_file(path, root)
        if not errors and code:
            print("statecharts: OK   — %s: станів %d, переходів %d"
                  % (name, len(code["states"]), sum(code["arrows"].values())))
        for e in errors:
            bad += 1
            print("statecharts: FAIL — %s: %s" % (name, e))
    if not files:
        print("statecharts: FAIL — немає docs/statecharts/*.puml")
        return 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
