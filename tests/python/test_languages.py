"""Exercise the combined grammar registry through the installed native wheel."""

import tempfile
import unittest
from pathlib import Path

from sourcequery import Index


class LanguageTests(unittest.TestCase):
    def test_same_named_methods_stay_in_their_own_language(self):
        typed = """class Card {
            void show(int title) { display(title); }
            void display(int text) {}
        }"""
        ruby = """class Card
          def show(title)
            display title
          end
          def display(text)
          end
        end"""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for filename, source in (("Card.JAVA", typed), ("Card.cs", typed), ("card.rb", ruby)):
                (root / filename).write_text(source, encoding="utf-8")

            with Index(root) as index:
                self.assertEqual(index.warnings, ())
                files = index.query("SELECT path, language, has_errors FROM files ORDER BY path")
                self.assertEqual(files.rows, (
                    ("Card.JAVA", "java", 0), ("Card.cs", "csharp", 0), ("card.rb", "ruby", 0),
                ))
                result = index.query("TRACE PARAMETER 'title' IN 'show'")
                self.assertEqual(len(result.rows), 3)
                for row, (filename, _, _) in zip(result.rows, files.rows):
                    with self.subTest(filename=filename):
                        hop = dict(zip(result.columns, row))
                        self.assertEqual(hop["origin_path"], filename)
                        self.assertEqual(hop["target_path"], filename)
                        self.assertEqual(hop["target_function"], "display")
                        self.assertEqual(hop["target_parameter"], "text")
                        self.assertEqual(hop["status"], "terminal")
