"""Go slice bounds and lexical captures in immediately spawned closures."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class GoExpressionTests(unittest.TestCase):
    def test_slice_forms_and_spawn_captures(self):
        source = """package demo
var shared int
type Runner struct { label int }
func (r Runner) run(a []int, low, high int) {
    _ = a[low:high]
    _ = a[:high:len(a)]
    _ = a[low+1:high:cap(a)]
    _ = a[:]
    _ = a[low]
    const fixed = 1
    local := a[low]
    go func(low int) {
        high := 2
        print(local, r.label, local, a[low], high, shared, fixed)
    }(low)
    go func(x int) { print(x) }(local)
    go func() { local := local + 1; print(local) }()
    go print(local)
    func() { print(local) }()
}
"""
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "sample.go").write_text(source, encoding="utf-8")
            with Index(directory) as index:
                self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                slices = index.query(
                    "SELECT f.name, s.line, s.operand, s.low, s.high, s.max, s.is_full "
                    "FROM go_slices s JOIN functions f ON f.id=s.function_id ORDER BY s.line"
                )
                self.assertEqual(slices.rows, (
                    ("run", 5, "a", "low", "high", None, 0),
                    ("run", 6, "a", None, "high", "len(a)", 1),
                    ("run", 7, "a", "low+1", "high", "cap(a)", 1),
                    ("run", 8, "a", None, None, None, 0),
                ))
                spawns = index.query(
                    "SELECT f.name, s.line, s.captures "
                    "FROM go_spawns s JOIN functions f ON f.id=s.function_id ORDER BY s.line"
                )
                self.assertEqual(spawns.rows, (
                    ("run", 12, "local,r,a"),
                    ("run", 16, ""),
                    ("run", 17, "local"),
                ))
