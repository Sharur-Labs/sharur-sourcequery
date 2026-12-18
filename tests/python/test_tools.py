import json
import tempfile
import unittest
from pathlib import Path
from types import MappingProxyType

from sourcequery import Index, IndexTools, QueryError


class IndexToolsTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.path = "app's.js"
        (self.root / self.path).write_text(
            "function greet(name) { display(name); }\n"
            "function display(text) {}\n",
            encoding="utf-8",
        )
        (self.root / "empty.js").touch()
        (self.root / "invalid.py").write_bytes(b"\xff")
        self.index = Index(self.root)
        self.addCleanup(self.index.close)
        self.tools = IndexTools(self.index)

    def test_definition_and_call_navigation(self):
        definitions = self.tools.call(
            "definitions", MappingProxyType({"name": "greet", "path": self.path})
        )
        self.assertEqual(definitions["rows"], [{
            "path": self.path, "line": 1, "column": 1, "end_line": 1,
            "function_name": "greet",
        }])
        self.assertEqual(definitions["row_count"], 1)
        self.assertEqual(definitions["columns"], list(definitions["rows"][0]))
        self.assertIn("invalid.py", definitions["warnings"][0])
        self.assertEqual(self.tools.definitions("greet", limit=0)["rows"], [])
        self.assertEqual(self.tools.definitions("greet'; SELECT 1; --")["rows"], [])

        calls = self.tools.calls_to("display", path=self.path)
        self.assertEqual(calls, self.tools.calls_from("greet", limit=1))
        self.assertEqual(calls["rows"], [{
            "path": self.path, "line": 1, "column": 24,
            "caller": "greet", "callee": "display",
        }])
        self.assertEqual(self.tools.calls_to("display", path="empty.js")["rows"], [])

    def test_overview_and_truncation(self):
        page = self.tools.overview(language="javascript", path=self.path, limit=1, offset=1)
        self.assertEqual(page["rows"][0]["function_name"], "display")
        self.assertEqual(page["rows"][0]["parameters"], "(text)")
        self.assertFalse(page["truncated"])
        self.assertIsNone(self.tools.overview(path="empty.js")["rows"][0]["function_name"])
        self.assertEqual(self.tools.call("overview_summary")["rows"], [{
            "language": "javascript", "files": 2, "definitions": 2,
            "call_sites": 1, "files_with_parse_errors": 0,
        }])

        (self.root / "many.js").write_text(
            "\n".join(f"function item{number}() {{}}" for number in range(1001)),
            encoding="utf-8",
        )
        with Index(self.root) as refreshed:
            result = IndexTools(refreshed).overview(path="many.js")
        self.assertEqual(result["row_count"], 1000)
        self.assertTrue(result["truncated"])

    def test_locate_and_trace_metadata(self):
        uses = self.tools.locate("name")
        self.assertEqual(uses["rows"][0]["callee"], "display")
        self.assertFalse(uses["trace"])
        self.assertEqual(uses["trace_rows"], [])

        location = self.tools.locate_line(self.path, 1)["rows"][0]
        self.assertEqual(location["function_name"], "greet")
        self.assertEqual(location["argument"], "name")

        traced = self.tools.trace("name", function="greet", path=self.path, callee="display")
        self.assertTrue(traced["trace"])
        self.assertEqual(traced["rows"][0]["target_parameter"], "text")
        self.assertEqual(traced["trace_rows"][0]["origin_line"], 1)
        self.assertEqual(traced["trace_rows"][0]["call_column"], location["call_column"])
        self.assertEqual(json.loads(json.dumps(traced, allow_nan=False)), traced)

    def test_lifecycle_source_and_destination(self):
        source = {"path": self.path, "line": 1, "column": 16, "symbol": "name"}
        destination = {"path": self.path, "line": 2, "column": 18, "symbol": "text"}
        open_walk = self.tools.lifecycle(source)
        self.assertEqual(open_walk["rows"][0]["destination"], "open")
        result = self.tools.call(
            "lifecycle", {"source": source, "destination": destination, "depth": 8}
        )
        self.assertIsNone(result["rows"][0]["parent"])
        self.assertEqual(result["rows"][0]["destination"], "reached")
        self.assertEqual(result["rows"][-1]["status"], "destination")

    def test_invalid_arguments_and_closed_index(self):
        anchor = {"path": self.path, "line": 1, "column": 16}
        invalid_calls = (
            ("query", {"statement": "SELECT 1"}, ValueError),
            ("_execute", {}, ValueError),
            (None, {}, TypeError),
            ("overview", ["javascript"], TypeError),
            ("definitions", {}, TypeError),
            ("definitions", {"name": "x", "file": self.path}, TypeError),
            ("definitions", {"name": 17}, TypeError),
            ("definitions", {"name": "x", "limit": True}, TypeError),
            ("definitions", {"name": "x", "limit": 2**63}, ValueError),
            ("calls_from", {"name": ""}, ValueError),
            ("calls_to", {"name": "x", "path": "\x00"}, ValueError),
            ("overview", {"offset": 1}, ValueError),
            ("overview", {"limit": 1, "offset": -1}, ValueError),
            ("locate_line", {"path": self.path, "line": 0}, ValueError),
            ("locate_line", {"path": self.path, "line": "1; SELECT 1"}, TypeError),
            ("trace", {"parameter": "name", "function": ""}, ValueError),
            ("lifecycle", {"source": {}}, ValueError),
            ("lifecycle", {"source": anchor, "destination": self.path}, TypeError),
            ("lifecycle", {"source": dict(anchor, extra="x")}, ValueError),
            ("lifecycle", {"source": dict(anchor, column=2**31)}, ValueError),
            ("lifecycle", {"source": anchor, "depth": 65}, ValueError),
            ("lifecycle", {"source": dict(anchor, line=99)}, QueryError),
        )
        for operation, arguments, error in invalid_calls:
            with self.subTest(operation=operation, arguments=arguments):
                with self.assertRaises(error):
                    self.tools.call(operation, arguments)
        self.assertEqual(self.tools.definitions("greet")["row_count"], 1)
        self.index.close()
        with self.assertRaisesRegex(QueryError, "closed"):
            self.tools.overview()

    def test_syntax_tables_and_rule_labels(self):
        (self.root / "math.rs").write_text(
            "fn f(x: u32) { (x + 1).checked_add(2); }", encoding="utf-8"
        )
        (self.root / "math.sq").write_text(
            "RULE 'add' WHEN ARITHMETIC = 'operator' AND OPERATION = '+' EMIT 'Addition';",
            encoding="utf-8",
        )
        with Index(self.root) as index:
            tools = IndexTools(index)
            for table in (
                "functions", "parameters", "calls", "arguments", "assignments",
                "python_defaults", "python_decorators", "rust_blocks", "rust_arithmetic",
                "go_spawns", "go_slices", "controller_macros", "expressions",
                "bracket_sites", "jsx_bindings", "property_reads", "annotations",
            ):
                with self.subTest(table=table):
                    data = tools.call("syntax", {"table": table, "path": self.path, "limit": 1})
                    self.assertIn("path", data["columns"])
                    self.assertLessEqual(len(data["rows"]), 1)
            self.assertEqual(tools.syntax("arguments", path=self.path)["rows"][0]["text"], "name")
            with self.assertRaises(ValueError):
                tools.syntax("calls; SELECT 1")
            result = tools.arithmetic(path="math.rs")
            self.assertEqual([r["operation"] for r in result["rows"]], ["+", "checked_add"])
            self.assertEqual(result["labels"], [{
                "row": 1, "rule": "add", "message": "Addition",
                "path": "math.rs", "line": 1, "column": 19,
            }])
            self.assertEqual(tools.arithmetic(limit=0)["labels"], [])
            self.assertEqual(index.query("ARITHMETIC").labels[0].rule, "add")
