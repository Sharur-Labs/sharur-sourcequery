"""Load Tree-sitter grammars and extract records from UTF-8 source files."""

from functools import lru_cache
from importlib import import_module

from tree_sitter import Language, Parser

from .model import SourceFile

LANGUAGES: dict[str, str] = {
    ".py": "python",
    ".pyw": "python",
    ".pyi": "python",
    ".js": "javascript",
    ".jsx": "javascript",
    ".mjs": "javascript",
    ".cjs": "javascript",
    ".ts": "typescript",
    ".mts": "typescript",
    ".cts": "typescript",
    ".tsx": "tsx",
}

_GRAMMARS = {
    "python": ("tree_sitter_python", "language"),
    "javascript": ("tree_sitter_javascript", "language"),
    "typescript": ("tree_sitter_typescript", "language_typescript"),
    "tsx": ("tree_sitter_typescript", "language_tsx"),
}


@lru_cache(maxsize=None)
def _grammar(language: str) -> Language:
    module, function = _GRAMMARS[language]
    return Language(getattr(import_module(module), function)())


def parse_file(path: str, source: bytes, language: str) -> SourceFile:
    """Parse a source file, retaining definitions from recoverable syntax errors."""
    if language not in _GRAMMARS:
        raise ValueError(f"Unsupported language: {language}")
    from .script import extract

    root = Parser(_grammar(language)).parse(source).root_node
    return SourceFile(path, language, extract(root, source, language), root.has_error)
