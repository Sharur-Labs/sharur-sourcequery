import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import MappingProxyType

from sourcequery import Index, QueryError, Result, TraceRow


class IndexTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source = self.root / "app.js"
        self.source.write_text(
            "function greet(name) { display(name); }\n"
            "function display(text) {}\n",
            encoding="utf-8",
        )

    def test_reuses_snapshot_and_named_bindings(self):
        with Index(self.root) as index:
            statement = """
                SELECT files.path, functions.name
                FROM functions JOIN files ON functions.file_id = files.id
                WHERE functions.name = :symbol
            """
            self.assertIn("CREATE TABLE functions", index.schema())
            self.assertEqual(index.warnings, ())
            self.assertEqual(
                index.query(statement, MappingProxyType({"symbol": "greet"})),
                Result(("path", "name"), (("app.js", "greet"),), False, False, ()),
            )
            self.source.write_text("function edited() {}\n", encoding="utf-8")
            self.assertEqual(index.query(statement, {"symbol": "display"}).rows,
                             (("app.js", "display"),))
        with Index(self.root) as refreshed:
            self.assertEqual(refreshed.query(statement, {"symbol": "greet"}).rows, ())
            self.assertEqual(refreshed.query(statement, {"symbol": "edited"}).rows,
                             (("app.js", "edited"),))

    def test_navigation_signatures_and_parameter_uses(self):
        with Index(self.root) as index:
            overview = index.query("OVERVIEW FILE 'app.js' LIMIT 1 OFFSET 1")
            self.assertEqual(overview.rows[0][-2:], ("display", "(text)"))
            self.assertEqual(index.query("OVERVIEW SUMMARY").rows, (("javascript", 1, 2, 1, 0),))
            uses = index.query("LOCATE ':name'")
            self.assertEqual(uses.rows[0][3:7], ("greet", "name", "display", 1))
            self.assertEqual(index.query("LOCATE :param", {"param": "name"}), uses)
            self.assertEqual(index.query("CALL TO 'display'"), index.query("CALLS TO 'display'"))
            self.assertEqual(index.query("CALL FROM 'greet'"), index.query("CALLS FROM 'greet'"))

    def test_preserves_sql_types_and_duplicate_column_names(self):
        with Index(bytes(self.root)) as index:
            result = index.query(
                "SELECT :text AS item, :bytes AS item, :empty, :integer, :real, :null",
                {"text": "café\x00x", "bytes": b"\x00\xff", "empty": b"",
                 "integer": -(2**63), "real": 1.5, "null": None},
            )
        self.assertEqual(result.columns, ("item", "item", ":empty", ":integer", ":real", ":null"))
        self.assertEqual(result.rows, (("café\x00x", b"\x00\xff", b"", -(2**63), 1.5, None),))

    def test_rejects_invalid_statements_and_bindings_then_keeps_querying(self):
        with Index(self.root) as index:
            for statement in (
                "DELETE FROM functions", "SELECT 1; SELECT 2", "SELECT :missing",
                "SELECT ?", "SELECT 1\x00", "SELECT CAST(x'ff' AS TEXT)",
            ):
                with self.subTest(statement=statement):
                    with self.assertRaises(QueryError):
                        index.query(statement)
            with self.assertRaises(QueryError):
                index.query("SELECT :number", {"number": 2**63})
            with self.assertRaises(TypeError):
                index.query("SELECT :number", {"number": []})
            with self.assertRaises(TypeError):
                index.query("SELECT 1", [("name", 1)])
            with self.assertRaises(TypeError):
                index.query("SELECT 1", {1: 1})
            self.assertEqual(index.query("SELECT COUNT(*) FROM functions").rows, ((2,),))

    def test_structured_trace_and_truncation(self):
        with Index(self.root) as index:
            trace = index.query(
                "TRACE PARAMETER :parameter IN :caller FILE :path TO :callee",
                {"parameter": "name", "caller": "greet", "path": "app.js", "callee": "display"},
            )
            bounded = index.query(
                "WITH RECURSIVE nums(n) AS (VALUES(1) UNION ALL SELECT n + 1 FROM nums "
                "WHERE n < 1100) SELECT n FROM nums"
            )
        self.assertTrue(trace.trace)
        self.assertFalse(trace.truncated)
        self.assertEqual(len(trace.rows), 1)
        self.assertIn("display", trace.rows[0])
        self.assertEqual(len(trace.trace_rows), 1)
        self.assertIsInstance(trace.trace_rows[0], TraceRow)
        self.assertEqual(trace.trace_rows[0].origin_line, 1)
        self.assertGreater(trace.trace_rows[0].call_column, 1)
        self.assertTrue(bounded.truncated)
        self.assertEqual(len(bounded.rows), 1000)
        self.assertEqual(bounded.trace_rows, ())

    def test_discovery_warnings_and_close(self):
        (self.root / "invalid.py").write_bytes(b"\xff")
        with self.assertRaises(OSError):
            Index(self.root / "missing")
        with self.assertRaises(OSError):
            Index(self.source)
        with self.assertRaisesRegex(RuntimeError, "test exception"):
            with Index(self.root) as index:
                self.assertEqual(len(index.warnings), 1)
                self.assertIn("invalid.py", index.warnings[0])
                raise RuntimeError("test exception")
        index.close()
        with self.assertRaisesRegex(QueryError, "closed"):
            index.query("SELECT 1")
        with self.assertRaisesRegex(QueryError, "closed"):
            index.schema()

    def test_indexes_definition_after_large_string_without_warnings(self):
        (self.root / "large.js").write_bytes(
            b'const padding = "' + b"x" * (4 * 1024 * 1024)
            + b'";\nfunction atEnd(parameter) {}\n'
        )
        with Index(self.root) as index:
            self.assertEqual(index.warnings, ())
            result = index.query(
                "SELECT files.path, functions.name, functions.line FROM functions "
                "JOIN files ON functions.file_id = files.id WHERE functions.name = 'atEnd'"
            )
            self.assertEqual(result.rows, (("large.js", "atEnd", 2),))

    def test_queries_can_share_one_index_across_threads(self):
        with Index(self.root) as index, ThreadPoolExecutor(max_workers=4) as executor:
            def run(value):
                return index.query("SELECT :value", {"value": value}).rows[0][0]

            self.assertEqual(tuple(executor.map(run, range(32))), tuple(range(32)))
