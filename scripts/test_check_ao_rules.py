"""Правила активних об'єктів (методичка ЛР5 §4.4): scripts/check_ao_rules.py."""

import contextlib
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_ao_rules as rules  # noqa: E402


class CheckAoRulesTest(unittest.TestCase):
    def check(self, files, exceptions=""):
        with tempfile.TemporaryDirectory(prefix="aorules_") as tmp:
            app = os.path.join(tmp, "App")
            os.makedirs(app)
            for name, text in files.items():
                path = os.path.join(app, name)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text)
            exc = os.path.join(tmp, "exceptions.txt")
            with open(exc, "w", encoding="utf-8") as f:
                f.write(exceptions)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = rules.main(["--app", app, "--exceptions", exc])
            return rc, out.getvalue()

    def test_clean_code_passes(self):
        rc, out = self.check({"env.c": "QACTIVE_POST(AO_Bus, &e->super, me);\n"})
        self.assertEqual(rc, 0, out)
        self.assertIn("PASS", out)

    def test_every_forbidden_api_fails(self):
        for call in ("xSemaphoreTake(m, 1)", "xQueueReceive(q, &v, 1)", "vTaskDelayUntil(&t, 1)",
                     "ulTaskNotifyTake(1, 1)", "vTaskNotifyGiveFromISR(t, &w)",
                     "xEventGroupWaitBits(g, 1, 1, 1, 1)", "xTimerStart(t, 0)", "HAL_Delay(5)"):
            with self.subTest(call=call):
                rc, out = self.check({"env.c": "void f(void)\n{\n  %s;\n}\n" % call})
                self.assertEqual(rc, 1, out)
                self.assertIn("env.c:3 " + call.split("(")[0], out)

    def test_headers_and_subdirectories_checked(self):
        rc, out = self.check({"env.h": "#define W() vTaskDelay(1)\n", "ao/bus.c": "HAL_Delay(1);\n"})
        self.assertEqual(rc, 1, out)
        self.assertIn("env.h:1", out)
        self.assertIn("ao/bus.c:1", out)

    def test_bsp_and_main_may_use_rtos_but_not_hal_delay(self):
        rc, out = self.check({"bsp.c": "xQueueReset(q);\n", "main.c": "vTaskDelay(1);\n"})
        self.assertEqual(rc, 0, out)
        rc, out = self.check({"bsp.c": "HAL_Delay(1);\n"})
        self.assertEqual(rc, 1, out)

    def test_comments_ignored_line_numbers_kept(self):
        rc, out = self.check({"a.c": "/* xQueueSend\n * HAL_Delay */\n// vTaskDelay\nint x;\n"})
        self.assertEqual(rc, 0, out)
        rc, out = self.check({"a.c": "/* раз\n два */ // три\nxQueueSend(q);\n"})
        self.assertIn("a.c:3 xQueueSend", out)

    def test_comment_marker_in_string_does_not_hide_code(self):
        rc, out = self.check({"a.c": 'puts("http://x /* "); HAL_Delay(1);\n'})
        self.assertEqual(rc, 1, out)

    def test_exception_allows_only_named_call(self):
        src = {"a.c": "xQueueReset(q);\nvTaskDelay(1);\n"}
        rc, out = self.check(src, "a.c | xQueueReset | вимірювання\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("WARN — виняток", out)
        self.assertIn("a.c:2 vTaskDelay", out)
        rc, out = self.check({"a.c": "xQueueReset(q);\n"}, "# c\n\na.c | xQueueReset | вимірювання\n")
        self.assertEqual(rc, 0, out)
        self.assertIn("винятків: 1", out)

    def test_exception_without_reason_or_unused_fails(self):
        rc, out = self.check({"a.c": "xQueueReset(q);\n"}, "a.c | xQueueReset |\n")
        self.assertEqual(rc, 1, out)
        rc, out = self.check({"a.c": "int x;\n"}, "a.c | xQueueReset | вимірювання\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("зайвий", out)


if __name__ == "__main__":
    unittest.main()
