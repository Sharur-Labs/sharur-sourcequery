"""Source locations and syntax records shared by all supported languages."""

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
