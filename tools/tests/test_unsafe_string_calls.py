import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import unsafe_string_calls as calls


class UnsafeStringCallTests(unittest.TestCase):
    def test_calls_are_counted(self):
        self.assertEqual(calls.count_calls("strcpy(a, b); std::sprintf(a, \"%s\", b);\n  Q_strcat (a, b);"), 3)

    def test_other_text_is_not_counted(self):
        for text in ("// strcpy(a, b)", "/* sprintf(a) */", 'Print("strcpy(a, b)");', "snprintf(a, 4, b);",
                     "my_strcpy(a, b);", "text.sprintf(a);", "char* strcpy(char* to, const char* from);"):
            with self.subTest(text=text):
                self.assertEqual(calls.count_calls(text), 0)

    def test_more_and_fewer_calls_are_reported(self):
        self.assertEqual(len(list(calls.problems({"a": 2, "b": 1}, {"a": 1, "b": 2}))), 2)
        self.assertEqual(list(calls.problems({"a": 1}, {"a": 1})), [])

    def test_no_new_calls_in_the_sources(self):
        allowed = json.loads(calls.LIST.read_text(encoding="utf-8"))
        self.assertEqual("\n".join(calls.problems(calls.scan(calls.ROOT), allowed)), "")


if __name__ == "__main__":
    unittest.main()
