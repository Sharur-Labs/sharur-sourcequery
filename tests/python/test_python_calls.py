"""Check Python dispatch targets independently of ordinary call arguments."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class PythonDispatchTests(unittest.TestCase):
    def test_target_argument_and_literal_kind(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "lookup.py").write_text(
                '''import importlib

def lookup(obj, attr, mod):
    getattr(obj, "title", attr)
    getattr(obj, attr, "fallback")
    importlib.import_module("pkg.core")
    importlib.import_module(mod, package="pkg")
    importlib.import_module(package="pkg", name=("pkg." "core"))
    getattr(obj, f"name_{attr}")
    obj.getattr(obj, "title")
    other.import_module("pkg.core")
    getattr(*attr)
''',
                encoding="utf-8",
            )
            with Index(root) as index:
                self.assertEqual(index.warnings, ())
                calls = index.query(
                    "SELECT callee, dispatch_kind, dispatch_target FROM calls ORDER BY line"
                )
                self.assertEqual(calls.rows, (
                    ("getattr", "dynamic_literal", '"title"'),
                    ("getattr", "dynamic_expr", "attr"),
                    ("importlib.import_module", "dynamic_literal", '"pkg.core"'),
                    ("importlib.import_module", "dynamic_expr", "mod"),
                    ("importlib.import_module", "dynamic_literal", '("pkg." "core")'),
                    ("getattr", "dynamic_expr", 'f"name_{attr}"'),
                    ("obj.getattr", "", ""),
                    ("other.import_module", "", ""),
                    ("getattr", "", ""),
                ))
