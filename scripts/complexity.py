#!/usr/bin/env python3
"""
Метрики складності прикладного коду SmartLock для трьох прошивок — super loop (ЛР3), FreeRTOS (ЛР4),
QP/C (ЛР5): M03 (методичка ЛР4 §7.3), I04 (методичка ЛР5 §8.5).

Рахує однаковим способом для будь-якої версії коду — прямо з git, без checkout:

  1. Рядки коду в firmware/App (*.c, *.h): фізичні, порожні, коментарі, код
     (як cloc: рядок, де є і код, і коментар, рахується кодом).
  2. Глобальні змінні, які змінюються в контексті переривань: змінні рівня файлу
     (static чи глобальні) з firmware/{App,Platform,Devices,Core/Src}, яким присвоюють
     значення (=, op=, ++, --) у функціях контексту ISR. Контекст ISR — обробники
     *_IRQHandler / *_Handler, колбеки HAL_*Callback, хуки FreeRTOS, що викликаються з
     переривання (vApplicationTickHook), і функції, які вони викликають (до 3 рівнів)
     у тих самих каталогах. Запис через вказівник скрипт не бачить — це обмеження методу.

«Скільки місць правити, щоб додати періодичну задачу» автоматично не рахується —
див. docs/metrics/complexity.md.

Приклад:
  python3 scripts/complexity.py --ref lab3 --ref lab4 --ref main --md docs/metrics/complexity_auto.md

I04 (ЛР5) додає: підхід за кодом; стани / переходи (QP/C — з docs/statecharts/*.puml без початкових
переходів, перевірка — Q_TRAN( у коді; ЛР3–ЛР4 — явні автомати enum *state_t, неявні — вручну в
complexity.md); API синхронізації ОС у App/ і м'ютекси / семафори власного коду; змінні, спільні для
кількох контекстів (ISR, головний цикл, задачі FreeRTOS, AO). Контексти й виклики шукаються статично:
вказівники на функції не розгортаються, крім таблиці Sched_Add (Sched_RunOnce / Sched_RunTask(IDX_…)),
тож результат — оцінка зверху, яку розбирають вручну (docs/metrics/complexity.md).
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

LOC_DIR = "firmware/App"
ISR_DIRS = ("firmware/App", "firmware/Platform", "firmware/Devices", "firmware/Core/Src")
ISR_ROOT_RE = re.compile(r"^(\w+_IRQHandler|\w+_Handler|HAL_\w*Callback|vApplicationTickHook)$")
NOT_ISR = {"Reset_Handler", "Error_Handler"}   # Error_Handler викликає код HAL, а не NVIC
CALL_DEPTH = 3
C_KEYWORDS = {
    "if", "for", "while", "switch", "return", "sizeof", "do", "else", "case", "default",
    "break", "continue", "goto", "static", "const", "volatile", "extern", "struct", "union",
    "enum", "typedef", "unsigned", "signed", "inline",
}


# ------------------------------------------------------------------ джерела

class Source:
    """Файли однієї версії коду: git-ref або каталог."""

    def __init__(self, ref: Optional[str] = None, root: Optional[Path] = None, repo: Path = Path(".")):
        self.ref, self.root, self.repo = ref, root, repo
        self.label = ref if ref else str(root)

    def list(self, directory: str) -> List[str]:
        if self.ref:
            out = subprocess.run(
                ["git", "-C", str(self.repo), "ls-tree", "-r", "--name-only", self.ref, directory],
                check=True, capture_output=True, text=True).stdout
            return sorted(p for p in out.splitlines() if p)
        base = self.root / directory
        return sorted(str(p.relative_to(self.root)) for p in base.rglob("*") if p.is_file()) if base.exists() else []

    def read(self, path: str) -> str:
        if self.ref:
            return subprocess.run(["git", "-C", str(self.repo), "show", f"{self.ref}:{path}"],
                                  check=True, capture_output=True).stdout.decode("utf-8", "replace")
        return (self.root / path).read_text(encoding="utf-8", errors="replace")

    def describe(self) -> str:
        if not self.ref:
            return self.label
        try:
            h = subprocess.run(["git", "-C", str(self.repo), "rev-parse", "--short", self.ref],
                               check=True, capture_output=True, text=True).stdout.strip()
            return f"{self.ref} ({h})" if h != self.ref else h
        except subprocess.CalledProcessError:
            return self.ref


# --------------------------------------------------------------- коментарі C

def split_code_comments(text: str) -> List[Tuple[str, bool]]:
    """Для кожного рядка: (код без коментарів, чи був у рядку коментар). Рядки й символи C враховано."""
    out: List[Tuple[str, bool]] = []
    in_block = False
    for line in text.splitlines():
        code: List[str] = []
        had_comment = in_block
        i, n = 0, len(line)
        quote: Optional[str] = None
        while i < n:
            c = line[i]
            if in_block:
                if line.startswith("*/", i):
                    in_block = False
                    i += 2
                else:
                    i += 1
                continue
            if quote:
                code.append(c)
                if c == "\\" and i + 1 < n:
                    code.append(line[i + 1])
                    i += 2
                    continue
                if c == quote:
                    quote = None
                i += 1
                continue
            if line.startswith("//", i):
                had_comment = True
                break
            if line.startswith("/*", i):
                in_block = True
                had_comment = True
                i += 2
                continue
            if c in "\"'":
                quote = c
            code.append(c)
            i += 1
        out.append(("".join(code), had_comment))
    return out


@dataclass
class Loc:
    files: int = 0
    physical: int = 0
    blank: int = 0
    comment: int = 0
    code: int = 0


def count_loc(src: Source, directory: str = LOC_DIR) -> Loc:
    loc = Loc()
    for path in src.list(directory):
        if not path.endswith((".c", ".h")):
            continue
        loc.files += 1
        for code, had_comment in split_code_comments(src.read(path)):
            loc.physical += 1
            if code.strip():
                loc.code += 1
            elif had_comment:
                loc.comment += 1
            else:
                loc.blank += 1
    return loc


# ------------------------------------------------------- глобальні й функції

RE_FUNC_HEAD = re.compile(r"(\w+)\s*\([^;{}]*\)\s*$", re.S)
RE_CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")


@dataclass
class CFile:
    path: str
    globals: Set[str] = field(default_factory=set)
    functions: Dict[str, str] = field(default_factory=dict)   # ім'я -> тіло
    static_globals: Set[str] = field(default_factory=set)     # видно лише в цьому файлі
    const_globals: Set[str] = field(default_factory=set)      # таблиці-константи: не стан
    static_funcs: Set[str] = field(default_factory=set)       # static-функції: лише свій файл


def parse_c(path: str, text: str) -> CFile:
    """Груба, але детермінована розбивка: верхній рівень файлу -> оголошення змінних і тіла функцій."""
    lines = split_code_comments(text)
    code = "\n".join(l for l, _ in lines)
    code = re.sub(r"^\s*#.*$", "", code, flags=re.M)          # препроцесор
    cf = CFile(path)
    depth = 0
    buf: List[str] = []       # текст верхнього рівня до '{' або ';'
    body: List[str] = []
    fname: Optional[str] = None
    in_initializer = False
    in_typedef = False         # «typedef struct {…} name;» — ім'я типу, а не змінна
    for ch in code:
        if depth == 0:
            if ch == "{":
                head = "".join(buf)
                m = RE_FUNC_HEAD.search(head)
                if m and "=" not in head and m.group(1) not in C_KEYWORDS:
                    fname = m.group(1)
                    if re.search(r"\bstatic\b", head[:m.start()].split(";")[-1].split("}")[-1]):
                        cf.static_funcs.add(fname)
                    body = []
                    in_initializer = False
                else:
                    fname = None
                    in_initializer = "=" in head      # ініціалізатор масиву / структури
                    in_typedef = re.search(r"\btypedef\b", head) is not None
                    if not in_initializer:
                        buf = []                       # struct / enum / union: тіло пропускаємо
                depth = 1
                continue
            if ch == ";":
                if not in_typedef:
                    add_declaration(cf, "".join(buf))
                in_typedef = False
                buf = []
                continue
            buf.append(ch)
        else:
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    if fname:
                        cf.functions[fname] = "".join(body)
                        buf = []
                    elif not in_initializer:
                        buf.append(" ")                # «struct {…} name;» — ім'я після '}'
                    fname = None
                    continue
            if fname:
                body.append(ch)
    return cf


def add_declaration(cf: CFile, decl: str) -> None:
    d = " ".join(decl.split())
    if not d or d.startswith(("typedef", "extern")) or "(" in d.split("=")[0]:
        return    # тип, зовнішнє оголошення, прототип чи вказівник на функцію
    left = d.split("=", 1)[0]
    is_static = re.match(r"^(?:\w+\s+)*static\b", left) is not None
    is_const = re.search(r"\bconst\b", left) is not None and "*" not in left
    for part in left.split(","):
        m = re.search(r"([A-Za-z_]\w*)\s*(\[[^\]]*\]\s*)*$", part.strip())
        if m and m.group(1) not in C_KEYWORDS:
            cf.globals.add(m.group(1))
            if is_static:
                cf.static_globals.add(m.group(1))
            if is_const:
                cf.const_globals.add(m.group(1))


def writes_to(body: str, name: str) -> bool:
    n = re.escape(name)
    pat = (rf"(\+\+|--)\s*{n}\b|\b{n}\s*(\[[^\]]*\]\s*)*(\.\w+\s*)*"
           rf"(\+\+|--|(\+|-|\*|/|%|&|\||\^|<<|>>)?=(?!=))")
    return re.search(pat, body) is not None


@dataclass
class IsrReport:
    roots: List[str]
    context: List[str]
    written: List[Tuple[str, str, List[str]]]   # (змінна, файл, функції ISR, що пишуть)


def isr_globals(src: Source) -> IsrReport:
    files: List[CFile] = []
    for d in ISR_DIRS:
        for path in src.list(d):
            if path.endswith(".c"):
                files.append(parse_c(path, src.read(path)))
    funcs: Dict[str, Tuple[CFile, str]] = {}
    for cf in files:
        for fn, body in cf.functions.items():
            funcs.setdefault(fn, (cf, body))

    roots = sorted(f for f in funcs if ISR_ROOT_RE.match(f) and f not in NOT_ISR)
    context: Set[str] = set(roots)
    frontier = set(roots)
    for _ in range(CALL_DEPTH):
        nxt = set()
        for f in frontier:
            for callee in RE_CALL.findall(funcs[f][1]):
                if callee in funcs and callee not in context and callee not in C_KEYWORDS:
                    nxt.add(callee)
        context |= nxt
        frontier = nxt

    written: List[Tuple[str, str, List[str]]] = []
    for cf in files:
        for g in sorted(cf.globals):
            writers = sorted(f for f in context if funcs[f][0] is cf and writes_to(funcs[f][1], g))
            # глобальна змінна може писатись і в ISR іншого файлу (не static)
            writers += sorted(f for f in context if funcs[f][0] is not cf
                              and g not in funcs[f][0].globals and writes_to(funcs[f][1], g)
                              and f not in writers)
            if writers:
                written.append((g, cf.path, writers))
    return IsrReport(roots, sorted(context), written)


# ------------------------------------------------- ЛР5 (I04): три підходи

# Підхід прошивки: за кодом, а не за банером (у ЛР5 банер лишився loop=freertos)
def detect_approach(src: Source) -> str:
    for path in src.list("firmware/App/ao"):
        if re.search(r"/ao_\w+\.c$", path) and "QActive_ctor" in src.read(path):
            return "QP/C"
    if "firmware/Core/Src/app_rtos.c" in src.list("firmware/Core/Src"):
        return "FreeRTOS"
    return "super loop"


# Збірки сценаріїв і вимірювальні модулі: у звичайній прошивці сценаріїв немає, а лічильники
# методичка (§8.5, «без вимірювальних лічильників») і qp-design.md §8 рахують окремо
SCENARIO_FILES = {"os_scenario.c", "qp_scenario.c", "os_cost.c"}
MEASURE_FILES = {"perf.c", "sched.c", "stats.c", "evt.c", "sl_diag.c", "qp_metrics.c", "os_metrics.c",
                 "bench.c", "stand_test.c", "self_test.c", "cam_test.c"}

RE_CREATE_TASK = re.compile(r"\b(?:CREATE|xTaskCreateStatic)\s*\(\s*&?(\w+)\s*,\s*\"(\w+)\"")
RE_SCHED_ADD = re.compile(r"\bSched_Add\s*\(\s*\"(\w+)\"\s*,\s*(\w+)\s*,")
RE_IDX_ENUM = re.compile(r"enum\s*\{([^}]*\bIDX_\w+[^}]*)\}", re.S)
RE_RUNTASK = re.compile(r"\bSched_RunTask\s*\(\s*(IDX_\w+)\s*\)")
RE_IDENT = re.compile(r"[A-Za-z_]\w*")


@dataclass
class Program:
    files: List[CFile]
    funcs: Dict[Tuple[str, str], str]           # (файл, ім'я) -> тіло
    by_name: Dict[str, List[Tuple[str, str]]]
    idx_fn: Dict[str, str]                      # IDX_<задача> -> функція з таблиці Sched_Add (ЛР3–ЛР4)
    sched_fns: List[str] = field(default_factory=list)   # усі функції з таблиці Sched_Add
    static: Set[Tuple[str, str]] = field(default_factory=set)   # static-функції (файл, ім'я)


def load_program(src: Source) -> Program:
    files: List[CFile] = []
    for d in ISR_DIRS:
        for path in src.list(d):
            if path.endswith(".c") and Path(path).name not in SCENARIO_FILES:
                files.append(parse_c(path, src.read(path)))
    funcs: Dict[Tuple[str, str], str] = {}
    by_name: Dict[str, List[Tuple[str, str]]] = {}
    static: Set[Tuple[str, str]] = set()
    for cf in files:
        for fn, body in cf.functions.items():
            funcs[(cf.path, fn)] = body
            by_name.setdefault(fn, []).append((cf.path, fn))
            if fn in cf.static_funcs:
                static.add((cf.path, fn))
    # Sched_RunTask(IDX_X) викликає функцію з таблиці: порядок Sched_Add = порядок enum IDX_
    idx_fn: Dict[str, str] = {}
    sched_fns: List[str] = []
    for path in src.list("firmware/App"):
        if not path.endswith("app_tasks.c"):
            continue
        text = "\n".join(c for c, _ in split_code_comments(src.read(path)))
        m = RE_IDX_ENUM.search(text)
        adds = RE_SCHED_ADD.findall(text)
        sched_fns = [fn for _, fn in adds]
        if m:
            idx = [x.split("=")[0].strip() for x in m.group(1).split(",") if x.strip()]
            idx = [x for x in idx if x != "IDX_COUNT"]
            idx_fn = {i: fn for i, (_, fn) in zip(idx, adds)}
    return Program(files, funcs, by_name, idx_fn, sched_fns, static)


def callees(prog: Program, key: Tuple[str, str]) -> Set[Tuple[str, str]]:
    path, _ = key
    body = prog.funcs[key]
    out: Set[Tuple[str, str]] = set()
    for name in set(RE_CALL.findall(body)):
        cands = prog.by_name.get(name)
        if not cands or name in C_KEYWORDS:
            continue
        same = [c for c in cands if c[0] == path]
        # static-функцію іншого файлу звідси не видно (лише вказівник, а їх не розгортаємо)
        out.update(same or [c for c in cands if c not in prog.static])
    for idx in RE_RUNTASK.findall(body):
        fn = prog.idx_fn.get(idx)
        if fn:
            out.update(prog.by_name.get(fn, []))
    if re.search(r"\bSched_RunOnce\s*\(", body):     # super loop: прохід по всій таблиці
        for fn in prog.sched_fns:
            out.update(prog.by_name.get(fn, []))
    return out


def reach(prog: Program, roots: Set[Tuple[str, str]], depth: Optional[int] = None) -> Set[Tuple[str, str]]:
    seen, frontier, level = set(roots), set(roots), 0
    while frontier and (depth is None or level < depth):
        nxt = set()
        for k in frontier:
            nxt |= callees(prog, k) - seen
        seen |= nxt
        frontier, level = nxt, level + 1
    return seen


def contexts(src: Source, prog: Program, approach: str) -> Dict[str, Set[Tuple[str, str]]]:
    """Контексти виконання: переривання + головний цикл (super loop) / задачі (FreeRTOS) / AO (QP/C)."""
    ctx: Dict[str, Set[Tuple[str, str]]] = {}
    isr_roots = {k for k in prog.funcs if ISR_ROOT_RE.match(k[1]) and k[1] not in NOT_ISR}
    ctx["ISR"] = reach(prog, isr_roots, CALL_DEPTH)
    if approach == "super loop":
        ctx["loop"] = reach(prog, {k for k in prog.funcs if k[1] == "main"})
    elif approach == "FreeRTOS":
        for cf in prog.files:
            if cf.path.endswith("app_rtos.c"):
                text = "\n".join(c for c, _ in split_code_comments(src.read(cf.path)))
                for fn, name in RE_CREATE_TASK.findall(text):
                    if fn in cf.functions:
                        ctx[f"task {name}"] = reach(prog, {(cf.path, fn)})
    else:
        for cf in prog.files:
            m = re.search(r"/ao_(\w+)\.c$", cf.path)
            if m and any("QActive_ctor" in b for b in cf.functions.values()):
                ctx[f"AO {m.group(1)}"] = reach(prog, {(cf.path, f) for f in cf.functions})
    return ctx


# Контексти, що лише друкують підсумки (STATS, MEM, DIAG, QSTAT): їхнє читання лічильника — вимір,
# а не спільний стан (qp-design.md §8: «пишуть AO та ISR, читає Console»)
PRINT_CONTEXTS = {"task cmd", "task logger", "AO console"}
# Лічильники й підсумки у модулях логіки — теж вимірювальні (DIAG / STAT)
RE_MEASURE_NAME = re.compile(r"(stats|dropped|max_depth|posted|lost|overrun|timeouts|errors|_err\b|unsaved|"
                             r"stored|burst|edges|rejected|_held\b|i2c_stats|cycles_per_us)", re.I)


@dataclass
class Shared:
    var: str
    path: str
    readers: List[str]
    writers: List[str]
    measure: bool


def shared_variables(src: Source, prog: Program, approach: str) -> List[Shared]:
    """Змінні рівня файлу, до яких звертаються ≥ 2 контексти, і хоча б один пише."""
    ctx = contexts(src, prog, approach)
    tokens = {k: set(RE_IDENT.findall(b)) for k, b in prog.funcs.items()}
    visible: Dict[str, List[CFile]] = {}            # ім'я -> файли, що оголошують
    for cf in prog.files:
        for g in cf.globals - cf.const_globals:
            visible.setdefault(g, []).append(cf)
    out: List[Shared] = []
    for cf in prog.files:
        for g in sorted(cf.globals - cf.const_globals):
            readers, writers = [], []
            for name, funcs in ctx.items():
                hit = wrote = False
                for k in funcs:
                    if g not in tokens[k]:
                        continue
                    if k[0] != cf.path and (g in cf.static_globals or
                                            any(o.path == k[0] for o in visible[g])):
                        continue        # static чужого файлу або своя змінна з тим самим ім'ям
                    hit = True
                    if writes_to(prog.funcs[k], g):
                        wrote = True
                        break
                if hit:
                    readers.append(name)
                if wrote:
                    writers.append(name)
            state_users = [r for r in readers if r in writers or r not in PRINT_CONTEXTS]
            if len(readers) >= 2 and writers:
                measure = (Path(cf.path).name in MEASURE_FILES or RE_MEASURE_NAME.search(g) is not None
                           or len(state_users) < 2)
                out.append(Shared(g, cf.path, readers, writers, measure))
    return out


# Синхронізація: виклики API в App/ і об'єкти, створені у власному коді (без збірок сценаріїв)
RE_SYNC_API = re.compile(r"\b(x(?:Semaphore|Queue|EventGroup)\w*|vSemaphore\w*|osMutex\w*)\s*\(")
RE_SYNC_CREATE = re.compile(r"\bx(?:Semaphore|Queue)Create(\w*?)(?:Static)?\s*\(")
RE_LOCK_ENUM = re.compile(r"\b(PLATFORM_LOCK_(?!COUNT\b)\w+)\b")


@dataclass
class SyncReport:
    app_calls: int                        # виклики API синхронізації ОС у firmware/App
    app_seam_locks: List[str]             # замки через шов app_os.h, що мають сильну реалізацію
    objects: List[Tuple[str, str]]        # (вид, де створюється) у власному коді


def sync_objects(src: Source, prog: Program) -> SyncReport:
    app_calls = 0
    for path in src.list("firmware/App"):
        if path.endswith((".c", ".h")):
            code = "\n".join(c for c, _ in split_code_comments(src.read(path)))
            app_calls += len(RE_SYNC_API.findall(code))
    # App_LogLock(): у ЛР4 — м'ютекс mLog (сильна версія в Core/Src), у ЛР5 — лише слабка порожня
    strong = {k[1] for k in prog.funcs if not k[0].endswith("app_os_weak.c")}
    used_app = any("App_LogLock" in b for k, b in prog.funcs.items() if k[0].startswith("firmware/App/"))
    seam = ["mLog (App_LogLock)"] if used_app and "App_LogLock" in strong else []
    objects: List[Tuple[str, str]] = []
    lock_names: Set[str] = set()
    for path in src.list("firmware/Platform"):
        if path.endswith(".h"):
            lock_names |= set(RE_LOCK_ENUM.findall("\n".join(c for c, _ in split_code_comments(src.read(path)))))
    for (path, fn), body in sorted(prog.funcs.items()):
        for kind in RE_SYNC_CREATE.findall(body):
            kind = kind or "Queue"
            if path.endswith("platform_os.c") and lock_names:
                # одна функція create() робить усі замки platform_lock_t: м'ютекси (двійковий
                # семафор — лише у збірці сценарію ОС 1B, PLATFORM_SPI_BINARY_SEM)
                objects += [("Mutex", f"{path}: {n}") for n in sorted(lock_names)]
                lock_names = set()
            elif not path.endswith("platform_os.c"):
                objects.append((kind, f"{path}: {fn}()"))
    return SyncReport(app_calls, seam, objects)


# Стани / переходи
RE_PUML_STATE = re.compile(r"^\s*state\s+(\w+)")
RE_PUML_ARROW = re.compile(r"^\s*(\[\*\]|\w+)\s*-+>\s*(\w+)")
RE_STATE_ENUM = re.compile(r"typedef\s+enum\s*\{([^}]*)\}\s*(\w*state_t)\s*;", re.S)


@dataclass
class StatesReport:
    explicit_states: int                  # QP/C — діаграми; ЛР3–ЛР4 — enum *state_t
    transitions: int                      # без початкових і внутрішніх
    initial: int                          # початкових переходів (верхній рівень і суперстани)
    q_tran: int                           # Q_TRAN( у коді — перевірка (разом із початковими)
    machines: List[Tuple[str, int, int]]  # (автомат, станів, переходів)


def states_transitions(src: Source, approach: str) -> StatesReport:
    machines: List[Tuple[str, int, int]] = []
    initial = q_tran = 0
    if approach == "QP/C":
        for path in src.list("docs/statecharts"):
            if not path.endswith(".puml"):
                continue
            states = trans = 0
            for line in src.read(path).splitlines():
                if line.strip().startswith("'"):
                    continue
                if RE_PUML_STATE.match(line):
                    states += 1
                m = RE_PUML_ARROW.match(line)
                if m:
                    if m.group(1) == "[*]":
                        initial += 1
                    else:
                        trans += 1
            machines.append((Path(path).stem, states, trans))
        for path in src.list("firmware/App/ao"):
            if path.endswith(".c"):
                code = "\n".join(c for c, _ in split_code_comments(src.read(path)))
                q_tran += len(re.findall(r"\bQ_TRAN\s*\(", code))
    else:
        texts = {p: "\n".join(c for c, _ in split_code_comments(src.read(p)))
                 for p in src.list("firmware/App") if p.endswith((".c", ".h"))}
        for path, text in texts.items():
            if re.search(r"(self_test|stand_test)", path):
                continue    # самоперевірка стенда (ЛР2), а не логіка продукту; у QP/C її теж не рахуємо
            for body, tname in RE_STATE_ENUM.findall(text):
                names = [x.split("=")[0].strip() for x in body.split(",") if x.strip()]
                names = [n for n in names if not n.endswith("_COUNT")]
                trans = 0
                for n in names:
                    for t in texts.values():
                        # перехід — присвоєння стану або виклик з ним; не порівняння і не case
                        trans += len(re.findall(rf"(?<![=!<>])=\s*{n}\b|\(\s*{n}\s*\)", t))
                machines.append((tname, len(names), trans))
    return StatesReport(sum(m[1] for m in machines), sum(m[2] for m in machines), initial, q_tran, machines)


# ------------------------------------------------------------------- звіт

@dataclass
class Result:
    src: Source
    approach: str
    loc: Loc
    isr: IsrReport
    states: StatesReport
    sync: SyncReport
    shared: List[Shared]


def analyse(src: Source) -> Result:
    approach = detect_approach(src)
    prog = load_program(src)
    return Result(src, approach, count_loc(src), isr_globals(src), states_transitions(src, approach),
                  sync_objects(src, prog), shared_variables(src, prog, approach))


def render(results: List[Result]) -> str:
    out = ["# Метрики складності (автоматично, `scripts/complexity.py`)", "",
           "| Метрика | " + " | ".join(f"`{r.src.describe()}`" for r in results) + " |",
           "| :--- | " + " | ".join("---:" for _ in results) + " |"]

    def locks(r: Result) -> int:
        return sum(1 for k, _ in r.sync.objects if k != "Queue")

    rows = [
        ("підхід (за кодом)", lambda r: r.approach),
        (f"файлів `*.c` / `*.h` у `{LOC_DIR}`", lambda r: r.loc.files),
        ("рядків коду (без порожніх і коментарів)", lambda r: r.loc.code),
        ("рядків коментарів", lambda r: r.loc.comment),
        ("фізичних рядків", lambda r: r.loc.physical),
        ("станів / переходів (QP/C — діаграми; ЛР3–ЛР4 — явні `enum *state_t`)",
         lambda r: f"{r.states.explicit_states} / {r.states.transitions}"),
        ("`Q_TRAN(` у коді AO (з початковими)", lambda r: r.states.q_tran if r.approach == "QP/C" else "—"),
        ("викликів API синхронізації ОС у `firmware/App`", lambda r: r.sync.app_calls),
        ("замків прикладного шару через шов `app_os.h`", lambda r: len(r.sync.app_seam_locks)),
        ("м'ютексів і семафорів, створених у власному коді", locks),
        ("функцій у контексті переривань", lambda r: len(r.isr.context)),
        ("глобальних змінних, що змінюються в перериваннях", lambda r: len(r.isr.written)),
        ("спільних змінних між контекстами (усі / без вимірювальних)",
         lambda r: f"{len(r.shared)} / {sum(1 for s in r.shared if not s.measure)}"),
    ]
    for title, fn in rows:
        out.append(f"| {title} | " + " | ".join(str(fn(r)) for r in results) + " |")
    for r in results:
        d = r.src.describe()
        out += ["", f"## `{d}` ({r.approach})", ""]
        if r.states.machines:
            out += ["Автомати (станів / переходів без початкових):", ""]
            out += [f"* `{n}` — {s} / {tr}" for n, s, tr in r.states.machines]
            if r.approach == "QP/C":
                out.append(f"* початкових переходів на діаграмах: {r.states.initial}; `Q_TRAN(` у коді: {r.states.q_tran}")
            out.append("")
        out += ["Синхронізація: " + (", ".join(f"{k} — `{w}`" for k, w in r.sync.objects) or "немає")
                + (f"; через шов `app_os.h`: {', '.join(r.sync.app_seam_locks)}" if r.sync.app_seam_locks else "")
                + ".", ""]
        out += ["Спільні змінні (контексти: `ISR`, `loop`, `task <ім'я>`, `AO <ім'я>`; «вимір» — лічильник або "
                "лише друк підсумку):", "",
                "| Змінна | Файл | Читають | Пишуть | Вимір |", "| :--- | :--- | :--- | :--- | :---: |"]
        for s in r.shared:
            out.append(f"| `{s.var}` | `{s.path}` | {', '.join(s.readers)} | {', '.join(s.writers)} | "
                       f"{'так' if s.measure else ''} |")
        out += ["", "Змінні, які змінюються в перериваннях:", "",
                "| Змінна | Файл | Хто змінює |", "| :--- | :--- | :--- |"]
        for g, path, writers in r.isr.written:
            out.append(f"| `{g}` | `{path}` | {', '.join(f'`{w}`' for w in writers)} |")
        out += ["", "Корені контексту переривань: " + ", ".join(f"`{x}`" for x in r.isr.roots) + "."]
    return "\n".join(out) + "\n"


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Метрики складності SmartLock (ЛР4 §7.3, ЛР5 §8.5)")
    ap.add_argument("--ref", action="append", default=[], help="git-ref (тег, гілка, коміт); можна кілька")
    ap.add_argument("--dir", action="append", type=Path, default=[], help="корінь робочої копії замість git-ref")
    ap.add_argument("--repo", type=Path, default=Path("."), help="репозиторій для --ref (типово поточний)")
    ap.add_argument("--md", type=Path, help="записати Markdown у файл")
    args = ap.parse_args(argv)
    sources = [Source(ref=r, repo=args.repo) for r in args.ref] + [Source(root=d) for d in args.dir]
    if not sources:
        sources = [Source(ref="lab3", repo=args.repo)]
    try:
        results = [analyse(s) for s in sources]
    except subprocess.CalledProcessError as e:
        print(f"Помилка git: {e.stderr.strip() if e.stderr else e}", file=sys.stderr)
        return 2
    text = render(results)
    if args.md:
        args.md.write_text(text, encoding="utf-8")
        print(f"complexity: записано {args.md}")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())