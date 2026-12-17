"""C and C++ return types, pointer arithmetic and signedness changes."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class CppTagTests(unittest.TestCase):
    def test_explicit_declarations_and_shadowing(self):
        c_source = """int *advance(int *ptr, int delta, unsigned limit) {
    unsigned width = (unsigned)delta;
    int cap = (int)limit;
    long same = (long)delta;
    { int ptr = 1; cap = ptr + delta; }
    return ptr + (delta + 1);
}
int sum(int x, int y) { return x + y; }
"""
        cpp_source = """std::string_view label() { return "ticket"; }
std::span<int> values(std::span<int> data) { return data; }
int& head(int *data) { return *data; }
auto tail(int *data) -> int* { return 1 + data; }
int number(unsigned n) { return static_cast<int>(n); }
unsigned count(int n) { return static_cast<unsigned>(n); }
int same(int n) { return static_cast<int>(n); }
"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "shape.c").write_text(c_source, encoding="utf-8")
            (root / "view.cpp").write_text(cpp_source, encoding="utf-8")
            with Index(root) as index:
                returns = index.query("SELECT name, return_kind FROM functions ORDER BY id")
                self.assertEqual(returns.rows, (
                    ("advance", "pointer"), ("sum", ""), ("label", "string_view"),
                    ("values", "span"), ("head", "reference"), ("tail", "pointer"),
                    ("number", ""), ("count", ""), ("same", ""),
                ))
                expressions = index.query(
                    "SELECT fn.name, e.kind, e.expression FROM expressions e "
                    "LEFT JOIN functions fn ON e.function_id = fn.id ORDER BY e.id"
                )
                self.assertEqual(expressions.rows, (
                    ("advance", "signed_to_unsigned", "(unsigned)delta"),
                    ("advance", "unsigned_to_signed", "(int)limit"),
                    ("advance", "pointer_arithmetic", "ptr + (delta + 1)"),
                    ("tail", "pointer_arithmetic", "1 + data"),
                    ("number", "unsigned_to_signed", "static_cast<int>(n)"),
                    ("count", "signed_to_unsigned", "static_cast<unsigned>(n)"),
                ))
