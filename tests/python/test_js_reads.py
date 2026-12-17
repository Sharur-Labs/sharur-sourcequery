"""Anchor lifecycle queries on JavaScript and TypeScript property references."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class PropertyReadTests(unittest.TestCase):
    def test_read_anchors_and_listener_filter(self):
        source = """function show(item) {}
function view(req) {
  const x = location.href;
  show(x);
  show(document.referrer);
  show(window.name);
  show(req.query.title);
  addEventListener("message", callback);
  addEventListener("click", callback);
  location.href = "next";
  other.name;
  req.save();
  delete req.field;
}
"""
        for extension in ("js", "ts", "tsx"):
            with self.subTest(extension=extension), tempfile.TemporaryDirectory() as directory:
                filename = f"view.{extension}"
                (Path(directory) / filename).write_text(source, encoding="utf-8")
                with Index(directory) as index:
                    reads = index.query(
                        "SELECT name, kind, line, column FROM property_reads ORDER BY line"
                    )
                    self.assertEqual(reads.rows, (
                        ("location.href", "read", 3, 13),
                        ("document.referrer", "read", 5, 8),
                        ("window.name", "read", 6, 8),
                        ("req.query.title", "read", 7, 8),
                        ("addEventListener", "message_listener", 8, 3),
                    ))
                    listeners = index.query(
                        "SELECT line FROM calls WHERE callee='addEventListener' ORDER BY line"
                    )
                    self.assertEqual(listeners.rows, ((8,), (9,)))
                    for name, _, line, column in reads.rows[:-1]:
                        path = index.query(
                            f"LIFECYCLE FROM :file LINE {line} COLUMN {column} SYMBOL :name "
                            "TO :file LINE 1 COLUMN 15 SYMBOL 'item'",
                            {"file": filename, "name": name},
                        )
                        origin = dict(zip(path.columns, path.rows[0]))
                        self.assertEqual(origin["kind"], "call_result")
                        self.assertEqual(origin["symbol"], name)
                        self.assertEqual(origin["destination"], "reached")

    def test_module_and_callback_have_distinct_owners(self):
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "page.tsx").write_text(
                "const title = window.name;\n"
                "window.addEventListener('message', () => show(location.hash));\n",
                encoding="utf-8",
            )
            with Index(directory) as index:
                rows = index.query(
                    "SELECT r.name, f.name FROM property_reads r "
                    "JOIN functions f ON r.function_id=f.id ORDER BY r.line,r.column"
                )
                self.assertEqual(rows.rows, (
                    ("window.name", "<module>"),
                    ("window.addEventListener", "<module>"),
                    ("location.hash", "<anonymous>"),
                ))
