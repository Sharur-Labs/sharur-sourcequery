from contextlib import ExitStack
import sqlite3
import unittest

from sourcequery.model import Argument, Assignment, Call, Function, Parameter, SourceFile
from sourcequery.sql import QueryEngine, QueryError


def _files():
    headline = Parameter("title", 1, 1, 13)
    direct = Argument("title", 1, 2, 10, 24, ("title",))
    alias = Argument("label", 1, 4, 29, 80, ("label",))
    function = Function(
        "present", 1, 1, 4, (headline,),
        (Call("emit", 2, 5, (direct,)), Call("renderers['plain'].emit", 4, 5, (alias,))),
        (Assignment("label", ("title",), 45, 0),),
    )
    caller = Function("present", 2, 1, 5, (), (Call("emit", 3, 3, ()),), ())
    return (
        SourceFile("layout.py", "python", (function,)),
        SourceFile("style.go", "go", (caller,), has_errors=True),
        SourceFile("empty.py", "python", ()),
    )


class QueryTests(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.engine = stack.enter_context(QueryEngine(iter(_files())))

    def test_definition_lookup_with_named_bindings(self):
        result = self.engine.query(
            """
            SELECT path, functions.line AS definition_line, functions.column
            FROM functions JOIN files ON files.id = functions.file_id
            WHERE functions.name = :name AND language = :language
            """,
            {"name": "present", "language": "python"},
        )

        self.assertEqual(result.columns, ("path", "definition_line", "column"))
        self.assertEqual(result.rows, (("layout.py", 1, 1),))
        self.assertFalse(result.truncated)

    def test_callers_across_languages(self):
        result = self.engine.query(
            """
            WITH callers AS (
                SELECT calls.line AS call_line, function_id
                FROM calls WHERE callee = :callee
            )
            SELECT language, path, name, call_line
            FROM callers JOIN functions ON function_id = functions.id
            JOIN files ON file_id = files.id
            ORDER BY path
            """,
            {"callee": "emit"},
        )

        self.assertEqual(result.rows, (
            ("python", "layout.py", "present", 2), ("go", "style.go", "present", 3),
        ))

    def test_general_aggregate_includes_empty_and_partial_files(self):
        result = self.engine.query(
            """
            SELECT language, COUNT(DISTINCT files.id), COUNT(functions.id),
                   COUNT(DISTINCT CASE WHEN has_errors THEN files.id END)
            FROM files LEFT JOIN functions ON files.id = functions.file_id
            GROUP BY language ORDER BY language
            """
        )

        self.assertEqual(result.rows, (("go", 1, 1, 1), ("python", 2, 1, 0)))

    def test_flows_view_can_join_back_to_arguments_and_parameters(self):
        result = self.engine.query(
            """
            SELECT call_line, argument, arguments.offset, via, parameters.column
            FROM flows JOIN arguments ON argument_id = arguments.id
            JOIN parameters ON parameter_id = parameters.id
            WHERE path = 'layout.py' ORDER BY call_line
            """
        )

        self.assertEqual(result.rows, ((2, "title", 24, "", 13), (4, "label", 80, "label", 13)))

    def test_trace_filters_matches_with_bound_values_and_doubled_quotes(self):
        result = self.engine.query(
            "-- start\nTrAcE PARAMETER :name IN 'present' /* callee */ TO 'renderers[''plain''].emit';",
            {"name": "title"},
        )

        self.assertEqual(result.columns, (
            "path", "function_name", "parameter", "via", "callee",
            "argument_position", "argument", "call_line",
        ))
        self.assertEqual(result.rows, ((
            "layout.py", "present", "title", "label", "renderers['plain'].emit", 1, "label", 4,
        ),))

    def test_trace_order_and_limit(self):
        result = self.engine.query("TRACE PARAMETER 'title' LIMIT 1;")

        self.assertEqual(result.rows, (("layout.py", "present", "title", "", "emit", 1, "title", 2),))
        self.assertFalse(result.truncated)
        self.assertEqual(self.engine.query("TRACE PARAMETER 'title' LIMIT 0;").rows, ())

    def test_named_bindings_and_trace_literals_preserve_sql_like_text(self):
        value = "title'; SELECT 'other'; --"
        trace_literal = value.replace("'", "''")

        self.assertEqual(self.engine.query("SELECT :value", {"value": value}).rows, ((value,),))
        self.assertEqual(self.engine.query("TRACE PARAMETER :value", {"value": value}).rows, ())
        self.assertEqual(self.engine.query(f"TRACE PARAMETER '{trace_literal}'").rows, ())
        sql = self.engine.query("SELECT 'TRACE PARAMETER ''title'''")
        self.assertEqual(sql.rows, (("TRACE PARAMETER 'title'",),))

    def test_invalid_trace_and_sql_binding(self):
        for statement in (
            "TRACE",
            "TRACE PARAMETER title",
            "TRACE PARAMETER :missing",
            "TRACE PARAMETER 'title' LIMIT -1",
            "TRACE PARAMETER 'title' LIMIT 9223372036854775808",
            "TRACE PARAMETER 'title' TO 'emit' IN 'present'",
            "TRACE PARAMETER 'title'; SELECT 1;",
            "SELECT :missing",
            "SELECT FROM files",
        ):
            with self.subTest(statement=statement), self.assertRaises(QueryError):
                self.engine.query(statement)
        with self.assertRaisesRegex(QueryError, "must be text"):
            self.engine.query("TRACE PARAMETER :name", {"name": 1})
        self.assertEqual(self.engine.query("SELECT COUNT(*) FROM files").rows, ((3,),))

    def test_mutation_and_multiple_statements_are_rejected(self):
        for statement in (
            "DELETE FROM functions",
            "WITH dummy(n) AS (VALUES (1)) DELETE FROM files RETURNING path",
            "PRAGMA query_only = OFF",
            "ATTACH DATABASE ':memory:' AS extra",
            "SELECT load_extension('unused')",
        ):
            with self.subTest(statement=statement), self.assertRaises(QueryError):
                self.engine.query(statement)
        with self.assertRaisesRegex(QueryError, "one statement at a time"):
            self.engine.query("SELECT 1; SELECT 2;")
        self.assertEqual(self.engine.query("SELECT COUNT(*) FROM files").rows, ((3,),))

    def test_errors_escape_terminal_control_characters(self):
        with self.assertRaisesRegex(QueryError, r"\\x1b"):
            self.engine.query('SELECT * FROM "unknown\x1btable"')

    def test_result_row_limit(self):
        statement = """
            WITH RECURSIVE numbers(n) AS (
                VALUES (1) UNION ALL SELECT n + 1 FROM numbers WHERE n < :total
            ) SELECT n FROM numbers
        """
        full = self.engine.query(statement, {"total": 1_000})
        limited = self.engine.query(statement, {"total": 1_001})

        self.assertEqual(full.rows, limited.rows)
        self.assertEqual(len(limited.rows), 1_000)
        self.assertFalse(full.truncated)
        self.assertTrue(limited.truncated)

    def test_result_byte_limit(self):
        result = self.engine.query("SELECT zeroblob(3000000) FROM files")

        self.assertEqual(len(result.rows), 2)
        self.assertTrue(result.truncated)

    @unittest.skipUnless(
        hasattr(sqlite3.Connection, "setlimit"), "SQLite value limits require Python 3.11+"
    )
    def test_sqlite_value_limit(self):
        with self.assertRaises(QueryError):
            self.engine.query("SELECT zeroblob(30000000)")

    def test_execution_budget_and_recovery(self):
        with self.assertRaisesRegex(QueryError, "execution budget"):
            self.engine.query("""
                WITH RECURSIVE numbers(n) AS (VALUES (1) UNION ALL SELECT n + 1 FROM numbers)
                SELECT MAX(n) FROM numbers
            """)

        self.assertEqual(self.engine.query("SELECT COUNT(*) FROM files").rows, ((3,),))

    def test_schema_describes_index(self):
        schema = self.engine.schema()

        self.assertIn("CREATE TABLE functions", schema)
        self.assertIn("CREATE VIEW flows", schema)
