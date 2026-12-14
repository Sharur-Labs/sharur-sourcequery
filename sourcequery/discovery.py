"""Discover and parse supported source files in a local directory."""

import os
from collections.abc import Callable, Iterator
from pathlib import Path

from .model import SourceFile
from .parser import LANGUAGES, parse_file


_SKIP_DIRECTORIES = {
    ".git",
    ".hg",
    ".svn",
    ".venv",
    "__pycache__",
    "build",
    "dist",
    "node_modules",
    "target",
    "venv",
}
_MAX_SOURCE_BYTES = 4 * 1024 * 1024


def _raise_walk_error(error: OSError) -> None:
    raise error


def discover(root: Path, warn: Callable[[str], None]) -> Iterator[SourceFile]:
    """Yield parsed files with paths relative to the index root."""
    root = root.expanduser().resolve(strict=True)
    if not root.is_dir():
        raise NotADirectoryError(f"expected a directory: {root}")

    for directory, subdirectories, filenames in os.walk(root, onerror=_raise_walk_error):
        subdirectories[:] = sorted(
            name for name in subdirectories if name not in _SKIP_DIRECTORIES
        )
        for filename in sorted(filenames):
            path = Path(directory) / filename
            language = LANGUAGES.get(path.suffix.lower())
            if not language or path.is_symlink() or not path.is_file():
                continue

            relative_path = path.relative_to(root).as_posix()
            try:
                relative_path.encode("utf-8")
                with path.open("rb") as stream:
                    source = stream.read(_MAX_SOURCE_BYTES + 1)
                if len(source) > _MAX_SOURCE_BYTES:
                    warn(f"skipping {relative_path}: file exceeds 4 MiB")
                    continue
                source.decode("utf-8")
            except UnicodeError:
                warn(f"skipping {relative_path}: path or source is not UTF-8")
                continue
            except OSError as error:
                warn(f"skipping {relative_path}: {error.strerror}")
                continue
            yield parse_file(relative_path, source, language)
