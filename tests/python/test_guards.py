"""Verify C and C++ conditional compilation context across navigation queries."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class GuardTests(unittest.TestCase):
    def test_nested_guards_and_unguarded_sibling(self):
        source = """#ifdef DEBUG
void logval(int y) {}
#endif
#ifdef FEATURE
void handle(int x) {
#if VERSION >= 2
  int alias = x;
  logval(alias);
#elif FAST
  display(x);
#else
  print(x);
#endif
  process(x);
}
#endif
void plain(int x) { process(x); }
"""
        outer = "#ifdef FEATURE"
        first = outer + " > #if VERSION >= 2"
        second = first + " > #elif FAST"
        last = second + " > #else"
        for filename in ("case.c", "case.cpp"):
            with self.subTest(filename=filename), tempfile.TemporaryDirectory() as root:
                (Path(root) / filename).write_text(source, encoding="utf-8")
                with Index(root) as index:
                    self.assertEqual(
                        index.query("SELECT name, preprocessor FROM functions ORDER BY line").rows,
                        (("logval", "#ifdef DEBUG"), ("handle", outer), ("plain", "")),
                    )
                    self.assertEqual(
                        index.query("SELECT name, preprocessor FROM assignments").rows,
                        (("alias", first),),
                    )
                    self.assertEqual(
                        index.query("SELECT line, preprocessor FROM calls ORDER BY line").rows,
                        ((8, first), (10, second), (12, last), (14, outer), (17, "")),
                    )
                    trace = index.query("TRACE PARAMETER 'x' IN 'handle'")
                    calls = {row[trace.columns.index("callee")]: dict(zip(trace.columns, row))
                             for row in trace.rows}
                    self.assertEqual(calls["logval"]["origin_preprocessor"], outer)
                    self.assertEqual(calls["logval"]["target_preprocessor"], "#ifdef DEBUG")
                    self.assertEqual(calls["logval"]["assignment_preprocessor"], "alias at 7:7 " + first)
                    self.assertEqual(calls["print"]["preprocessor"], last)
                    lifecycle = index.query(
                        f"LIFECYCLE FROM '{filename}' LINE 5 COLUMN 17 SYMBOL 'x'"
                    )
                    line = lifecycle.columns.index("line")
                    branches = lifecycle.columns.index("branches")
                    self.assertEqual(
                        {row[line]: row[branches] for row in lifecycle.rows},
                        {2: "#ifdef DEBUG", 5: outer, 7: first, 8: first,
                         10: second, 12: last, 14: outer},
                    )
