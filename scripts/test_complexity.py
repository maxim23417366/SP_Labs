#!/usr/bin/env python3
"""Автотести для scripts/complexity.py (M03, ЛР4 §7.3) на штучному коді з відомою відповіддю."""

import tempfile
import unittest
from pathlib import Path

from complexity import (Source, count_loc, detect_approach, isr_globals, load_program, shared_variables,
                        split_code_comments, states_transitions, sync_objects)

APP_C = """\
/* заголовок
 * у два рядки */
#include "app.h"

static int s_count;            // лічильник
int g_mode = 1;

int App_Step(void)
{
    const char *s = "не // коментар";
    s_count++;   /* код і коментар в одному рядку */

    return s_count;
}
"""

APP_H = """\
#pragma once
int App_Step(void);
"""

PLATFORM_C = """\
#include "platform.h"

typedef struct { int a; } pair_t;
static volatile unsigned ev_pending[3];
static volatile unsigned ev_lost;
static unsigned only_main;
static pair_t s_pair;
static const int k_table[2] = { 1, 2 };
void (*s_hook)(void);
int Platform_Read(int x);

static void ev_mark(int i)
{
    if (ev_pending[i]) {
        ev_lost++;
    }
    ev_pending[i] = 1U;
    s_pair.a = i;
}

void EXTI0_IRQHandler(void)
{
    ev_mark(0);
}

void Reset_Handler(void)
{
    only_main = 5;
}

int Platform_Read(int x)
{
    only_main += x;
    return ev_pending[x] == 1U;
}
"""


class ComplexityTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        root = Path(self._tmp.name)
        (root / "firmware/App").mkdir(parents=True)
        (root / "firmware/Platform").mkdir(parents=True)
        (root / "firmware/App/app.c").write_text(APP_C, encoding="utf-8")
        (root / "firmware/App/app.h").write_text(APP_H, encoding="utf-8")
        (root / "firmware/Platform/platform_io.c").write_text(PLATFORM_C, encoding="utf-8")
        self.src = Source(root=root)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_comment_stripping_respects_strings(self) -> None:
        lines = split_code_comments('x = "a // b"; // c\n/* d */ y = 1;')
        self.assertEqual(lines[0], ('x = "a // b"; ', True))
        self.assertEqual(lines[1][0].strip(), "y = 1;")

    def test_loc(self) -> None:
        loc = count_loc(self.src)
        self.assertEqual(loc.files, 2)
        self.assertEqual(loc.physical, 14 + 2)
        self.assertEqual(loc.comment, 2)        # два рядки блочного коментаря
        self.assertEqual(loc.blank, 3)
        self.assertEqual(loc.code, 16 - 2 - 3)  # «s_count++; /* … */» — код

    def test_isr_globals(self) -> None:
        rep = isr_globals(self.src)
        self.assertEqual(rep.roots, ["EXTI0_IRQHandler"])        # Reset_Handler — не переривання
        self.assertIn("ev_mark", rep.context)
        written = {g: w for g, _, w in rep.written}
        self.assertEqual(set(written), {"ev_pending", "ev_lost", "s_pair"})
        self.assertEqual(written["ev_lost"], ["ev_mark"])
        self.assertNotIn("only_main", written)                    # пише лише код поза ISR
        self.assertNotIn("k_table", written)


def write(root: Path, files: dict) -> Source:
    for rel, text in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")
    return Source(root=root)


# FreeRTOS: дві задачі пишуть кільце модуля App; третя (cmd) лише друкує лічильник
RTOS_FILES = {
    "firmware/App/ring.c": """\
static int s_q[4];
static int s_head;
static unsigned s_dropped;
static const int k_len = 4;
void Ring_Put(int v) { s_q[s_head] = v; s_head++; if (s_head >= k_len) { s_dropped++; } }
int Ring_Take(void) { s_head--; return s_q[s_head]; }
unsigned Ring_Dropped(void) { return s_dropped; }
""",
    "firmware/App/app_os_weak.c": "__attribute__((weak)) void App_LogLock(void) { }\n",
    "firmware/App/storage.c": "void App_LogLock(void);\nvoid Store(void) { App_LogLock(); }\n",
    "firmware/Core/Src/app_rtos.c": """\
void Ring_Put(int v);
int Ring_Take(void);
unsigned Ring_Dropped(void);
void App_LogLock(void) { xSemaphoreTake(0, 0); }
static void prod_task(void *a) { Ring_Put(1); }
static void cons_task(void *a) { (void)Ring_Take(); }
static void cmd_task(void *a) { (void)Ring_Dropped(); }
void AppRtos_Start(void)
{
  CREATE(prod_task, "prod", 128, 3, s1, t1, w1);
  CREATE(cons_task, "cons", 128, 2, s2, t2, w2);
  CREATE(cmd_task, "cmd", 128, 1, s3, t3, w3);
}
""",
    "firmware/Platform/platform_os.h": "typedef enum { PLATFORM_LOCK_I2C, PLATFORM_LOCK_SPI, PLATFORM_LOCK_COUNT } platform_lock_t;\n",
    "firmware/Platform/platform_os.c": """\
static void *create(int which)
{
  return xSemaphoreCreateMutexStatic(0);
}
""",
}

QP_FILES = {
    "firmware/App/ao/ao_door.c": """\
static QState Door_initial(void *me, void const *par) { QActive_ctor(me, 0); return Q_TRAN(&Door_closed); }
static QState Door_closed(void *me, void const *e) { return Q_TRAN(&Door_open); }
static QState Door_open(void *me, void const *e) { return Q_TRAN(&Door_closed); }
""",
    "docs/statecharts/door.puml": """\
@startuml door
' code: firmware/App/ao/ao_door.c Door
state door {
  state closed
  state open
  [*] --> closed
}
[*] --> door
closed --> open : OPEN
open --> closed : CLOSE
@enduml
""",
}


class ThreeApproachesTest(unittest.TestCase):
    """I04: ті самі метрики для super loop, FreeRTOS і QP/C (методичка ЛР5 §8.5)."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_detect_approach(self) -> None:
        self.assertEqual(detect_approach(write(self.root / "a", {"firmware/App/app.c": APP_C})), "super loop")
        self.assertEqual(detect_approach(write(self.root / "b", RTOS_FILES)), "FreeRTOS")
        self.assertEqual(detect_approach(write(self.root / "c", QP_FILES)), "QP/C")

    def test_qp_states_from_diagram_without_initial(self) -> None:
        st = states_transitions(write(self.root, QP_FILES), "QP/C")
        self.assertEqual(st.machines, [("door", 3, 2)])     # суперстан + 2 стани; 2 переходи без [*]
        self.assertEqual(st.initial, 2)
        self.assertEqual(st.q_tran, 3)                       # з початковим

    def test_explicit_enum_automaton(self) -> None:
        src = write(self.root, {"firmware/App/fsm.c": """\
typedef enum { ST_IDLE = 0, ST_RUN, ST_COUNT } run_state_t;
static run_state_t s;
void go(run_state_t n) { s = n; }
void Step(void) { if (s == ST_IDLE) { go(ST_RUN); } else { s = ST_IDLE; } }
"""})
        st = states_transitions(src, "super loop")
        self.assertEqual(st.machines, [("run_state_t", 2, 2)])   # порівняння s == ST_IDLE — не перехід

    def test_sync_objects_and_seam(self) -> None:
        src = write(self.root, RTOS_FILES)
        rep = sync_objects(src, load_program(src))
        self.assertEqual(rep.app_calls, 0)                       # App/ бачить лише шов
        self.assertEqual(rep.app_seam_locks, ["mLog (App_LogLock)"])
        self.assertEqual([k for k, _ in rep.objects], ["Mutex", "Mutex"])   # обидва PLATFORM_LOCK_*

    def test_seam_without_strong_lock_is_not_a_lock(self) -> None:
        files = dict(RTOS_FILES)
        files["firmware/Core/Src/app_rtos.c"] = files["firmware/Core/Src/app_rtos.c"].replace(
            "void App_LogLock(void) { xSemaphoreTake(0, 0); }\n", "")
        src = write(self.root, files)
        self.assertEqual(sync_objects(src, load_program(src)).app_seam_locks, [])

    def test_shared_variables_between_tasks(self) -> None:
        src = write(self.root, RTOS_FILES)
        shared = {s.var: s for s in shared_variables(src, load_program(src), "FreeRTOS")}
        self.assertEqual(set(shared), {"s_q", "s_head", "s_dropped"})   # k_len — константа
        self.assertEqual(shared["s_head"].writers, ["task prod", "task cons"])
        self.assertFalse(shared["s_q"].measure)
        self.assertTrue(shared["s_dropped"].measure)       # лічильник, cmd лише друкує


if __name__ == "__main__":
    unittest.main()