"""JSX and TSX bindings are navigable argument sites."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class JsxTests(unittest.TestCase):
    def test_attribute_trace_excludes_plain_text(self):
        source = """function Card(value, label) {
  return <Panel href={value} src={value} action={value}
    dangerouslySetInnerHTML={{__html: value}} {...value}>
    label
  </Panel>;
}
"""
        expected = (
            ("href", "value", 0),
            ("src", "value", 0),
            ("action", "value", 0),
            ("dangerouslySetInnerHTML", "{__html: value}", 0),
            ("...", "value", 1),
        )
        for filename in ("Card.jsx", "Card.tsx"):
            with self.subTest(filename=filename), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                (root / filename).write_text(source, encoding="utf-8")
                with Index(root) as index:
                    bindings = index.query(
                        "SELECT name, expression, is_spread FROM jsx_bindings ORDER BY line, column"
                    )
                    self.assertEqual(bindings.rows, expected)
                    trace = index.query("TRACE PARAMETER 'value' IN 'Card'")
                    sites = [dict(zip(trace.columns, row)) for row in trace.rows]
                    self.assertEqual({site["status"] for site in sites}, {"sink"})
                    self.assertCountEqual(
                        [(site["callee"], site["argument"]) for site in sites],
                        [(name, value) for name, value, _ in expected],
                    )
                    self.assertEqual(index.query("TRACE PARAMETER 'label' IN 'Card'").rows, ())
                    self.assertEqual(index.query("LOCATE ':label'").rows, ())

    def test_bindings_match_call_owners_after_nested_functions(self):
        source = """function plain() { return <p/>; } const top = <Panel href="test" />;
function Main(items, p) {
  const buttons = items.map(item => <button action={item} />);
  return <img src={p} />;
}
"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "Owners.jsx").write_text(source, encoding="utf-8")
            with Index(root) as index:
                owners = index.query(
                    "SELECT b.name, f.name FROM jsx_bindings b "
                    "JOIN functions f ON f.id=b.function_id "
                    "JOIN calls c ON c.function_id=f.id AND c.callee=b.name "
                    "AND c.line=b.line AND c.column=b.column ORDER BY b.line"
                )
                self.assertEqual(owners.rows, (
                    ("href", "<module>"), ("action", "<anonymous>"), ("src", "Main"),
                ))
