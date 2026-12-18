"""Bracket syntax, literal classification and initializer attribution."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class BracketTests(unittest.TestCase):
    def test_keys_and_factories_follow_syntactic_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "code.js").write_text(
                """function select(key) {
  let obj = Object.create(null);
  obj[key] = obj["start"];
  obj[0]; obj[`text`]; obj[`${key}`];
  { const obj = new Map(); obj?.[key]; }
  obj = make(obj[key]);
  obj[key + 1];
  obj = {};
  obj[key];
  const keys = [key];
  return obj.title;
}""",
                encoding="utf-8",
            )
            (root / "code.ts").write_text(
                """function use(key: string) {
  const obj = new Map();
  obj![key as string];
  obj['field' as const];
  function nested(obj: Record<string,string>) { return obj[key]; }
  return obj[key];
}""",
                encoding="utf-8",
            )
            (root / "code.tsx").write_text(
                "const Card = ({key}) => <b>{Object.create(null)[key]}</b>;",
                encoding="utf-8",
            )
            with Index(root) as index:
                self.assertEqual(index.warnings, ())
                rows = index.query("""
                    SELECT fn.name, b.line, b.object, b.key, b.non_literal, b.factory
                    FROM bracket_sites b JOIN files f ON f.id=b.file_id
                    LEFT JOIN functions fn ON fn.id=b.function_id
                    ORDER BY f.path, b.line, b.column
                """).rows

        create = "Object.create(null)"
        self.assertEqual(rows, (
            ("select", 3, "obj", "key", 1, create),
            ("select", 3, "obj", '"start"', 0, create),
            ("select", 4, "obj", "0", 0, create),
            ("select", 4, "obj", "`text`", 0, create),
            ("select", 4, "obj", "`${key}`", 1, create),
            ("select", 5, "obj", "key", 1, "new Map()"),
            ("select", 6, "obj", "key", 1, create),
            ("select", 7, "obj", "key + 1", 1, "make(obj[key])"),
            ("select", 9, "obj", "key", 1, None),
            ("use", 3, "obj!", "key as string", 1, "new Map()"),
            ("use", 4, "obj", "'field' as const", 0, "new Map()"),
            ("nested", 5, "obj", "key", 1, None),
            ("use", 6, "obj", "key", 1, "new Map()"),
            ("Card", 1, create, "key", 1, create),
        ))
