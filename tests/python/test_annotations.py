"""Check class and method annotations and their links to overloaded definitions."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class AnnotationTests(unittest.TestCase):
    def test_type_and_method_owners(self):
        java = """package demo;
@Tag("class") class C {
  @Field int x;
  @Tag("method") @Mark void show(@Param int x) {}
  @Tag(value = "second", more = @Inner) void show() {}
  @Tag("nested") class D {
    @Mark void show() {}
  }
}
"""
        csharp = """namespace demo;
[Tag("class")] class C {
  [Field] int x;
  [Tag("method"), Mark] void show([Param] int x) {}
  [return: Result] [Tag("second", More = 2)] int show() => 1;
  [Tag("nested")] class D {
    [Mark] void show() {}
  }
}
"""
        for filename, source, args in (
            ("C.java", java, '(value = "second", more = @Inner)'),
            ("C.cs", csharp, '("second", More = 2)'),
        ):
            with self.subTest(filename=filename), tempfile.TemporaryDirectory() as directory:
                (Path(directory) / filename).write_text(source, encoding="utf-8")
                with Index(directory) as index:
                    self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                    result = index.query(
                        "SELECT a.enclosing_type, a.level, a.method_name, a.name, "
                        "a.arguments, f.line FROM annotations a "
                        "LEFT JOIN functions f ON f.id = a.function_id "
                        "ORDER BY a.line, a.column"
                    )
                    self.assertEqual(result.rows, (
                        ("demo.C", "class", None, "Tag", '("class")', None),
                        ("demo.C", "method", "show", "Tag", '("method")', 4),
                        ("demo.C", "method", "show", "Mark", None, 4),
                        ("demo.C", "method", "show", "Tag", args, 5),
                        ("demo.C.D", "class", None, "Tag", '("nested")', None),
                        ("demo.C.D", "method", "show", "Mark", None, 7),
                    ))
