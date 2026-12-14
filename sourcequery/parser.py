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
    ".c": "c",
    ".h": "cpp",
    ".cc": "cpp",
    ".cp": "cpp",
    ".cpp": "cpp",
    ".cxx": "cpp",
    ".c++": "cpp",
    ".hh": "cpp",
    ".hpp": "cpp",
    ".hxx": "cpp",
    ".h++": "cpp",
    ".ipp": "cpp",
    ".tpp": "cpp",
    ".rs": "rust",
    ".go": "go",
}

_GRAMMARS = {
    "python": ("tree_sitter_python", "language"),
    "javascript": ("tree_sitter_javascript", "language"),
    "typescript": ("tree_sitter_typescript", "language_typescript"),
    "tsx": ("tree_sitter_typescript", "language_tsx"),
    "c": ("tree_sitter_c", "language"),
    "cpp": ("tree_sitter_cpp", "language"),
    "rust": ("tree_sitter_rust", "language"),
    "go": ("tree_sitter_go", "language"),
}


@lru_cache(maxsize=None)
def _grammar(language: str) -> Language:
    module, function = _GRAMMARS[language]
    return Language(getattr(import_module(module), function)())


def parse_file(path: str, source: bytes, language: str) -> SourceFile:
    """Parse a source file, retaining definitions from recoverable syntax errors."""
    if language not in _GRAMMARS:
        raise ValueError(f"Unsupported language: {language}")
    if language in {"python", "javascript", "typescript", "tsx"}:
        from .script import extract
    else:
        from .native import extract

    root = Parser(_grammar(language)).parse(source).root_node
    return SourceFile(path, language, extract(root, source, language), root.has_error)
