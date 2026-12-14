"""Exercise the module entry point on a small local repository."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class CliTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name) / "sample project"
        (self.root / "ui").mkdir(parents=True)
        (self.root / "home.py").write_text(
            "def assemble(title):\n"
            "    label = title\n"
            "    display(label)\n"
            "    display('Welcome')\n",
            encoding="utf-8",
        )
        (self.root / "ui" / "render.JS").write_text(
            "function display(label) { return label.toUpperCase(); }\n",
            encoding="utf-8",
        )

    def launch(self, *args, script=None, path=None):
        return subprocess.run(
            [sys.executable, "-m", "sourcequery", str(path or self.root), *args],
            input=script,
            capture_output=True,
            text=not isinstance(script, bytes),
            timeout=15,
        )

    def test_inventory_and_definition_query(self):
        result = self.launch(
            "-q",
            """SELECT files.path, files.language, functions.name, functions.line
               FROM files JOIN functions ON functions.file_id = files.id
               WHERE functions.name IN ('assemble', 'display')
               ORDER BY files.path""",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            [line.split() for line in result.stdout.splitlines()[2:]],
            [["home.py", "python", "assemble", "1"],
             ["ui/render.JS", "javascript", "display", "1"]],
        )

    def test_find_callers_by_named_binding(self):
        result = self.launch(
            "--param", "callee=display", "-q",
            """SELECT files.path, functions.name, calls.line
               FROM calls JOIN functions ON functions.id = calls.function_id
               JOIN files ON files.id = functions.file_id
               WHERE calls.callee = :callee ORDER BY calls.line""",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            [line.split() for line in result.stdout.splitlines()[2:]],
            [["home.py", "assemble", "3"], ["home.py", "assemble", "4"]],
        )

    def test_trace_accepts_literals_and_bindings(self):
        literal = self.launch(
            "-q", "TRACE PARAMETER 'title' IN 'assemble' TO 'display' LIMIT 1;"
        )
        bound = self.launch(
            "--param", "parameter=title", "--param", "caller=assemble",
            "-q", "TRACE PARAMETER :parameter IN :caller TO 'display';",
        )
        self.assertEqual(literal.returncode, 0, literal.stderr)
        self.assertEqual(bound.returncode, 0, bound.stderr)
        self.assertEqual(bound.stdout, literal.stdout)
        self.assertEqual(
            bound.stdout.splitlines()[2].split(),
            ["home.py", "assemble", "title", "label", "display", "1", "label", "3"],
        )
        self.assertEqual(len(bound.stdout.splitlines()), 3)

    def test_piped_shell_handles_multiline_queries_and_bindings(self):
        result = self.launch(script=(
            ".help\n"
            ".schema\n"
            ".param prefix=blue;berry\n"
            "/* start */ SELECT :prefix\n"
            "  || ';pie' AS label FROM files LIMIT 1 /* finish */; SELECT 21 AS value;\n"
            ".params\n"
            ".unset prefix\n"
            ".params\n"
            ".quit\n"
            "SELECT 'ignored';\n"
        ))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(
            "TRACE PARAMETER value [IN value] [TO value] [LIMIT n]", result.stdout
        )
        self.assertIn("functions", result.stdout)
        self.assertIn("blue;berry;pie", result.stdout)
        self.assertIn("21", result.stdout)
        self.assertIn('{"prefix": "blue;berry"}', result.stdout)
        self.assertIn("{}", result.stdout)
        self.assertNotIn("sourcequery>", result.stdout)
        self.assertNotIn("ignored", result.stdout)

    def test_piped_shell_reports_error_and_runs_remaining_query(self):
        result = self.launch(script="SELECT missing FROM files;\nSELECT 'recovered'\n")
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing", result.stderr)
        self.assertIn("recovered", result.stdout)

    def test_piped_shell_recovers_after_invalid_utf8_input(self):
        result = self.launch(script=b'SELECT\n"\xff";\nSELECT 42 AS answer;\n')
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stderr, b"error: shell input must be valid UTF-8\n")
        self.assertEqual(result.stdout.splitlines(), [b"answer", b"------", b"42"])

    def test_generated_directories_symlinks_and_large_files_are_skipped(self):
        for dirname in (".git", "node_modules", "target", "venv", "dist"):
            directory = self.root / dirname
            directory.mkdir()
            (directory / "ignored.py").write_bytes(b"def ignored(): pass")
        (self.root / "large.py").write_bytes(b"#" * (4 * 1024 * 1024 + 1))
        (self.root / "sample\x1b.py").write_bytes(b"# comment\n\xff")
        (self.root / "alias.py").symlink_to(self.root / "home.py")
        (self.root / "link").symlink_to(self.root / "ui", target_is_directory=True)
        result = self.launch("-q", "SELECT path FROM files ORDER BY path")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines()[2:], ["home.py", "ui/render.JS"])
        self.assertIn("large.py", result.stderr)
        self.assertIn("sample\\x1b.py", result.stderr)
        self.assertNotIn("\x1b", result.stderr)

    def test_display_limits_cell_width_and_escapes_controls(self):
        long_value = "x" * 1000
        result = self.launch(
            "-q", "SELECT :title AS body, char(27) AS control",
            "--param", f"title={long_value}",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("…", result.stdout)
        self.assertIn("\\x1b", result.stdout)
        self.assertNotIn("\x1b", result.stdout)
        self.assertLess(len(result.stdout), 500)

    def test_missing_directory_reports_error(self):
        result = self.launch("-q", "SELECT 1", path=self.root / "missing")
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing", result.stderr)
        self.assertEqual(result.stdout, "")
