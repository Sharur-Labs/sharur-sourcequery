"""The quickstart must give the same answer in every supported grammar."""

import subprocess
import sys
import unittest
from pathlib import Path

from sourcequery.discovery import discover
from sourcequery.sql import QueryEngine


EXAMPLES = Path(__file__).resolve().parents[2] / "examples" / "greetings"


class GreetingsTest(unittest.TestCase):
    def test_trace_quickstart(self):
        files = list(discover(EXAMPLES, self.fail))
        self.assertCountEqual(
            [file.language for file in files],
            ["c", "cpp", "go", "javascript", "python", "rust", "tsx", "typescript"],
        )
        self.assertEqual([file.path for file in files if file.has_errors], [])
        with QueryEngine(files) as engine:
            trace = engine.query("TRACE PARAMETER 'name' IN 'greet' TO 'display';")
            rows = [dict(zip(trace.columns, row)) for row in trace.rows]
            self.assertCountEqual([row["path"] for row in rows], [f.path for f in files])
            for row in rows:
                with self.subTest(path=row["path"]):
                    self.assertEqual(row["via"], "label")
                    self.assertEqual(row["argument"], "label")
                    line = (EXAMPLES / row["path"]).read_text(encoding="utf-8").splitlines()[
                        row["call_line"] - 1
                    ]
                    self.assertIn("display(label)", line)

    def test_piped_tour(self):
        result = subprocess.run(
            [sys.executable, "-m", "sourcequery", str(EXAMPLES)],
            input=(EXAMPLES / "tour.sql").read_text(encoding="utf-8"),
            text=True,
            capture_output=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("next_call", result.stdout)
        self.assertIn("console.log", result.stdout)
        self.assertIn("fmt.Printf", result.stdout)
