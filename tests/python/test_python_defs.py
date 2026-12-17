"""Python declaration metadata stays linked to the exact definition."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class PythonDefinitionTests(unittest.TestCase):
    def test_decorators_and_defaults_on_same_named_functions(self):
        source = """@router.get("/items")
@wrap
async def find(required, names: list = [], options={}, *, seen=set(), user=Depends(load)):
    pass

@module
class Store:
    @classmethod
    def find(cls, value=(), user=api.Depends(dependency=users.load)):
        pass

def plain(required):
    result = Depends(load)

f = lambda a='[]', b=Depends(): a
"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "defs.py").write_text(source, encoding="utf-8")
            with Index(root) as index:
                self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                decorators = index.query("""
                    SELECT f.name, f.line, d.expression
                    FROM python_decorators d JOIN functions f ON f.id = d.function_id
                    ORDER BY d.id
                """)
                self.assertEqual(decorators.rows, (
                    ("find", 3, '@router.get("/items")'),
                    ("find", 3, "@wrap"),
                    ("find", 9, "@classmethod"),
                ))
                defaults = index.query("""
                    SELECT f.line, d.parameter, d.expression, d.mutable_literal, d.depends_callable
                    FROM python_defaults d JOIN functions f ON f.id = d.function_id
                    ORDER BY d.id
                """)
                self.assertEqual(defaults.rows, (
                    (3, "names", "[]", 1, None),
                    (3, "options", "{}", 1, None),
                    (3, "seen", "set()", 1, None),
                    (3, "user", "Depends(load)", 0, "load"),
                    (9, "value", "()", 0, None),
                    (9, "user", "api.Depends(dependency=users.load)", 0, "users.load"),
                    (15, "a", "'[]'", 0, None),
                    (15, "b", "Depends()", 0, None),
                ))
