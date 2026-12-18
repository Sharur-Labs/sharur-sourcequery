"""Distinguish Go package selectors by their file-local imports."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class GoImportTests(unittest.TestCase):
    def test_import_paths_follow_aliases_and_lexical_shadowing(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "normal.go").write_text(
                """package sample
import (
    "path"
    "path/filepath"
)
func paths(s string) {
    path.Clean(s)
    filepath.Clean(s)
    Clean(s)
}
func object(path Cleaner, s string) {
    path.Clean(s)
}
""", encoding="utf-8")
            (root / "alias.go").write_text(
                """package sample
import (
    filepath "path"
    path "path/filepath"
)
func reversed(s string) {
    path.Clean(s)
    filepath.Clean(s)
    {
        path := cleaner{}
        path.Clean(s)
    }
    path.Clean(s)
}
""", encoding="utf-8")
            (root / "ambiguous.go").write_text(
                """package sample
import (
    p "path"
    p "path/filepath"
)
func ambiguous(s string) {
    p.Clean(s)
}
""", encoding="utf-8")
            with Index(root) as index:
                result = index.query(
                    "SELECT f.name, c.callee, c.import_path FROM calls c "
                    "JOIN functions f ON f.id = c.function_id ORDER BY f.name, c.line"
                )
                self.assertEqual(result.rows, (
                    ("ambiguous", "p.Clean", ""),
                    ("object", "path.Clean", ""),
                    ("paths", "path.Clean", "path"),
                    ("paths", "filepath.Clean", "path/filepath"),
                    ("paths", "Clean", ""),
                    ("reversed", "path.Clean", "path/filepath"),
                    ("reversed", "filepath.Clean", "path"),
                    ("reversed", "path.Clean", ""),
                    ("reversed", "path.Clean", "path/filepath"),
                ))
