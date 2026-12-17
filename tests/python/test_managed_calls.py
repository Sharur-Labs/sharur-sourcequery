"""Preserve Java and C# receivers and direct comparison arguments."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class ManagedCallTests(unittest.TestCase):
    def test_qualified_calls_and_enum_arguments(self):
        java = """class Request {
    void handle(Request req, Request other) {
        req.getRequestURI();
        req.getServletPath();
        other.getRequestURI();
    }
}
"""
        csharp = """class Name {
    void Check(string name) {
        name.ToLower();
        name.ToLowerInvariant();
        name.Contains("a", StringComparison.Ordinal);
        name.Equals("b", comparisonType: (System.StringComparison.OrdinalIgnoreCase));
        Log("StringComparison.Ordinal");
        Log(Other.Ordinal);
        Log(name.Contains("c", StringComparison.CurrentCulture));
    }
}
"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "Request.java").write_text(java, encoding="utf-8")
            (root / "Name.cs").write_text(csharp, encoding="utf-8")
            with Index(root) as index:
                self.assertEqual(index.query("SELECT sum(has_errors) FROM files").rows, ((0,),))
                calls = index.query(
                    "SELECT c.qualified_name, c.string_comparison FROM calls c "
                    "JOIN functions fn ON fn.id = c.function_id "
                    "JOIN files f ON f.id = fn.file_id "
                    "ORDER BY f.path, c.line, c.column"
                )
                self.assertEqual(calls.rows, (
                    ("name.ToLower", ""),
                    ("name.ToLowerInvariant", ""),
                    ("name.Contains", "StringComparison.Ordinal"),
                    ("name.Equals", "System.StringComparison.OrdinalIgnoreCase"),
                    ("Log", ""),
                    ("Log", ""),
                    ("Log", ""),
                    ("name.Contains", "StringComparison.CurrentCulture"),
                    ("req.getRequestURI", ""),
                    ("req.getServletPath", ""),
                    ("other.getRequestURI", ""),
                ))
                named = index.query(
                    "SELECT a.text FROM arguments a JOIN calls c ON c.id = a.call_id "
                    "WHERE c.qualified_name = 'name.Equals' AND a.position = 2"
                )
                self.assertEqual(named.rows, (
                    ("comparisonType: (System.StringComparison.OrdinalIgnoreCase)",),
                ))
