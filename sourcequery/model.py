"""Syntax records with 1-based lines and columns and zero-based byte offsets.

Columns count UTF-8 bytes. End offsets are exclusive.
"""

from dataclasses import dataclass


@dataclass(frozen=True)
class Parameter:
    name: str
    position: int
    line: int
    column: int


@dataclass(frozen=True)
class Argument:
    text: str
    position: int
    line: int
    column: int
    offset: int
    identifiers: tuple[str, ...]


@dataclass(frozen=True)
class Call:
    callee: str
    line: int
    column: int
    arguments: tuple[Argument, ...]


@dataclass(frozen=True)
class Assignment:
    """A binding update that applies when analysis reaches its offset.

    A nonzero scope_end bounds a lexical binding. Empty identifiers remove
    previously tracked references from the binding.
    """

    name: str
    identifiers: tuple[str, ...]
    offset: int
    scope_end: int


@dataclass(frozen=True)
class Function:
    name: str
    line: int
    column: int
    end_line: int
    parameters: tuple[Parameter, ...]
    calls: tuple[Call, ...]
    assignments: tuple[Assignment, ...]


@dataclass(frozen=True)
class SourceFile:
    path: str
    language: str
    functions: tuple[Function, ...]
    has_errors: bool = False
