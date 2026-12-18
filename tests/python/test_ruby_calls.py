"""Ruby call spellings, dynamic targets and argument forms."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class RubyCallTests(unittest.TestCase):
    def test_dispatch_targets_and_argument_shapes(self):
        source = """class Example
  def route(obj, name, args, opts)
    obj.send(:render, *args, title: name, **opts)
    public_send(name, name:)
    method_missing(:read)
    name.constantize
    obj.permit!
    obj.permit(:name)
    obj.sender(name)
    print("**opts", :key => name)
  end
  def relay(...)
    send(:show, ...)
  end
end
"""
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / "example.rb").write_text(source, encoding="utf-8")
            with Index(directory) as index:
                self.assertEqual(index.query("SELECT has_errors FROM files").rows, ((0,),))
                calls = index.query(
                    "SELECT callee, dispatch_kind, dispatch_target FROM calls ORDER BY line"
                )
                self.assertEqual(calls.rows, (
                    ("obj.send", "dynamic", ":render"),
                    ("public_send", "dynamic", "name"),
                    ("method_missing", "dynamic", ":read"),
                    ("name.constantize", "dynamic", "name"),
                    ("obj.permit!", "mass_assignment", "obj"),
                    ("obj.permit", "", ""),
                    ("obj.sender", "", ""),
                    ("print", "", ""),
                    ("send", "dynamic", ":show"),
                ))
                arguments = index.query(
                    "SELECT text, keyword_key, splat FROM arguments "
                    "WHERE keyword_key <> '' OR splat <> '' ORDER BY line, position"
                )
                self.assertEqual(arguments.rows, (
                    ("*args", "", "*"),
                    ("title: name", "title", ""),
                    ("**opts", "", "**"),
                    ("name:", "name", ""),
                    (":key => name", ":key", ""),
                    ("...", "", "..."),
                ))
