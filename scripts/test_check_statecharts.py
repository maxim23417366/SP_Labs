"""Звірка діаграм станів з кодом: scripts/check_statecharts.py (ЛР5)."""

import contextlib
import io
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_statecharts as sc  # noqa: E402

CODE = """
static QState Bus_initial(Bus *me, void const *par) {
    return Q_TRAN(&Bus_serving);
}
static QState Bus_serving(Bus *me, QEvt const *e) {
    switch (e->sig) {
        case Q_ENTRY_SIG: return Q_HANDLED();
        case REQ_SIG: /* Q_TRAN(&Bus_fault) у коментарі не рахується */
            if (bad) { return Q_TRAN(&Bus_fault); }
            return Q_HANDLED();
        default: return Q_SUPER(&QHsm_top);
    }
}
static QState Bus_fault(Bus *me, QEvt const *e) {
    switch (e->sig) {
        case RECOVER_SIG: return Q_TRAN(&Bus_serving);
        default: return Q_SUPER(&Bus_serving);
    }
}
"""
PUML = """
state serving {
  state fault
}
serving : entry / x
[*] --> serving
serving --> fault : REQ [третій збій] / DONE
fault --> serving : RECOVER
note right of serving : ігнорує: RECOVER
note right of fault : ігнорує: нічого
"""


class CheckStatechartsTest(unittest.TestCase):
    def diff(self, puml):
        return sc.compare(sc.parse_puml(puml), sc.parse_code(CODE, "Bus"))

    def test_matching_diagram(self):
        self.assertEqual(self.diff(PUML), [])

    def test_transitions_in_helper_belong_to_calling_state(self):
        code = CODE.replace(
            "static QState Bus_fault(",
            "static QState recover_end(Bus *me, int ok) {\n"
            "    return ok ? Q_TRAN(&Bus_serving) : Q_TRAN(&Bus_fault);\n}\n"
            "static QState Bus_fault(").replace(
            "case RECOVER_SIG: return Q_TRAN(&Bus_serving);",
            "case RECOVER_SIG: return recover_end(me, 1);\n"
            "        case RETRY_SIG: return recover_end(me, 0);")
        puml = PUML.replace("fault --> serving : RECOVER\n",
                            "fault --> serving : RECOVER [вдалося]\nfault --> fault : RETRY\n")
        self.assertEqual(sc.compare(sc.parse_puml(puml), sc.parse_code(code, "Bus")), [])

    def test_initial_inside_superstate_is_q_init(self):
        code = CODE.replace("case Q_ENTRY_SIG: return Q_HANDLED();",
                            "case Q_ENTRY_SIG: return Q_HANDLED();\n"
                            "        case Q_INIT_SIG: return Q_TRAN(&Bus_fault);")
        puml = PUML.replace("  state fault\n", "  state fault\n  [*] --> fault\n")
        self.assertEqual(sc.compare(sc.parse_puml(puml), sc.parse_code(code, "Bus")), [])

    def test_scenario_only_code_is_ignored(self):
        code = CODE.replace(
            "        case RECOVER_SIG: return Q_TRAN(&Bus_serving);",
            "#ifndef QP_SCN_X\n#define QP_SCN_X 0U\n#endif\n"
            "#if (QP_SCN_X != 0U)\n"
            "        case SAMPLE_SIG: return Q_TRAN(&Bus_serving);\n"
            "#else\n"
            "        case RECOVER_SIG: return Q_TRAN(&Bus_serving);\n"
            "#endif\n"
            "#ifdef QP_SCN_Y\n        case PROBE_SIG: return Q_HANDLED();\n#endif")
        self.assertEqual(sc.compare(sc.parse_puml(PUML), sc.parse_code(code, "Bus")), [])
        # звичайний #if не чіпається: сигнал з нього має бути на діаграмі
        code = CODE.replace("        case RECOVER_SIG:",
                            "#if (TBD_X != 0U)\n        case PROBE_SIG: return Q_HANDLED();\n#endif\n"
                            "        case RECOVER_SIG:")
        self.assertNotEqual(sc.compare(sc.parse_puml(PUML), sc.parse_code(code, "Bus")), [])

    def test_differences_are_reported(self):
        cases = {
            "fault --> serving : RECOVER\n": "fault --> serving: у коді 1 Q_TRAN, на діаграмі 0",
            "serving : entry / x\n": "немає на діаграмі: entry",
            "note right of fault : ігнорує: нічого\n": "fault: немає note",
            "[*] --> serving\n": "початкових переходів",
        }
        for line, want in cases.items():
            with self.subTest(line=line):
                self.assertIn(line, PUML)
                self.assertTrue(any(want in e for e in self.diff(PUML.replace(line, ""))))
        extra = self.diff(PUML + "state ghost\nserving : GHOST / y\n")
        self.assertTrue(any("стану ghost немає в коді" in e for e in extra))
        self.assertTrue(any("немає в коді: GHOST" in e for e in extra))
        flat = PUML.replace("state serving {", "state serving").replace("\n}\n", "\n")
        self.assertTrue(any("суперстан" in e for e in self.diff(flat)))

    def test_sequence_signals_must_exist_in_ao_h(self):
        ao_h = "enum Signals { TAMPER_SIG, LOG_SIG, /* OLD_SIG */ MAX_SIG };"
        text = "' sequence: x\nSecurity -> Lock : TAMPER\\nt = 1 мс\nLock --> Storage : LOG {TAMPER}\n"
        self.assertEqual(sc.check_sequence(text, ao_h), ({"TAMPER", "LOG"}, []))
        self.assertEqual(sc.check_sequence(text + "A -> B : OLD\n", ao_h)[1], ["немає в ao.h: OLD"])

    def test_repository_diagrams_match_code(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = sc.main(os.path.dirname(HERE))
        self.assertEqual(rc, 0, out.getvalue())


if __name__ == "__main__":
    unittest.main()
