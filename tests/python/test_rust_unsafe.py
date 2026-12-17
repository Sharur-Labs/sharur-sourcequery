"""Check Rust lexical unsafe contexts and boundary calls independently."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class RustUnsafeTests(unittest.TestCase):
    def test_lexical_context_and_call_spelling(self):
        source = """fn normal() {
  before();
  unsafe {
    fn inner() { inside(); }
    transmute(value);
    core::mem::transmute::<i32, u32>(n);
    MaybeUninit::assume_init(u);
    ptr::add(p, 1);
    p.offset(2);
    std::slice::from_raw_parts(p, 2);
    if enabled { nested(); }
  }
  after();
}
extern "C" fn bridge() { ffi(); }
extern "C" { fn api(); }
extern "Rust" fn ordinary() { outside(); }
"""
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "items.rs").write_text(source, encoding="utf-8")
            with Index(directory) as index:
                self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                functions = index.query("SELECT name, in_unsafe FROM functions ORDER BY line")
                self.assertEqual(functions.rows, (
                    ("normal", 0), ("inner", 1), ("bridge", 1), ("api", 1), ("ordinary", 0),
                ))
                blocks = index.query(
                    "SELECT f.name, b.line, b.in_unsafe FROM rust_blocks b "
                    "JOIN functions f ON b.function_id = f.id ORDER BY b.line"
                )
                self.assertEqual(blocks.rows, (
                    ("normal", 1, 0), ("normal", 3, 1), ("inner", 4, 1),
                    ("normal", 11, 1), ("bridge", 15, 1), ("ordinary", 17, 0),
                ))
                calls = index.query(
                    "SELECT callee, in_unsafe, boundary_sink FROM calls ORDER BY line"
                )
                self.assertEqual(calls.rows, (
                    ("before", 0, 0),
                    ("inside", 1, 0),
                    ("transmute", 1, 1),
                    ("core::mem::transmute::<i32, u32>", 1, 1),
                    ("MaybeUninit::assume_init", 1, 1),
                    ("ptr::add", 1, 1),
                    ("p.offset", 1, 1),
                    ("std::slice::from_raw_parts", 1, 1),
                    ("nested", 1, 0),
                    ("after", 0, 0),
                    ("ffi", 1, 0),
                    ("outside", 0, 0),
                ))

    def test_unsafe_call_in_closure_has_its_own_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "closure.rs").write_text(
                "fn f(){let a = |v| unsafe { transmute(v) }; normal();}", encoding="utf-8"
            )
            with Index(directory) as index:
                self.assertEqual(index.query(
                    "SELECT name, callee, c.in_unsafe, boundary_sink "
                    "FROM functions f JOIN calls c ON f.id=c.function_id ORDER BY c.column"
                ).rows, (("<closure>", "transmute", 1, 1), ("f", "normal", 0, 0)))
