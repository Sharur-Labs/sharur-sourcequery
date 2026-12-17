"""Reusable access to the native Sourcequery index."""

from collections.abc import Mapping
from dataclasses import dataclass
from importlib import import_module
from os import PathLike

SQLiteValue = str | int | float | bytes | None
IndexPath = str | bytes | PathLike[str] | PathLike[bytes]


class QueryError(ValueError):
    """A statement could not run against the native index."""


@dataclass(frozen=True, slots=True)
class TraceRow:
    """Origin and call metadata for a row produced by TRACE."""

    origin_id: int
    origin_line: int
    origin_column: int
    call_column: int
    argument_path: str
    parent_chain: str


@dataclass(frozen=True, slots=True)
class RuleLabel:
    """One .sq match with a one-based result row and source coordinates."""

    row: int
    rule: str
    message: str
    path: str
    line: int
    column: int


@dataclass(frozen=True, slots=True)
class Result:
    """Column names and typed values in result order."""

    columns: tuple[str, ...]
    rows: tuple[tuple[SQLiteValue, ...], ...]
    truncated: bool
    trace: bool
    trace_rows: tuple[TraceRow, ...]
    labels: tuple[RuleLabel, ...] = ()


class Index:
    """Index a directory once and reuse it for read-only queries."""

    def __init__(self, path: IndexPath = "."):
        try:
            self._native = import_module("._native_index", __package__)
        except ModuleNotFoundError as error:
            if error.name != "sourcequery._native_index":
                raise
            raise ImportError(
                "The native Sourcequery extension is missing. "
                "Install with python -m pip install . or run make python from a source checkout."
            ) from error
        try:
            self._handle, warnings = self._native.open_index(path)
        except ValueError as error:
            raise QueryError(str(error)) from error
        self._warnings = tuple(warnings.splitlines())

    @property
    def warnings(self) -> tuple[str, ...]:
        """Discovered paths skipped while indexing, with their reasons."""
        return self._warnings

    def _require_open(self):
        handle = self._handle
        if handle is None:
            raise QueryError("Index is closed.")
        return handle

    def query(
        self, statement: str, parameters: Mapping[str, SQLiteValue] | None = None
    ) -> Result:
        """Run SQL or a navigation command. Built-ins include matching .sq labels."""
        handle = self._require_open()
        if parameters is not None and not isinstance(parameters, Mapping):
            raise TypeError("Parameters must be a mapping.")
        bindings = {} if parameters is None else dict(parameters)
        try:
            columns, rows, truncated, trace, trace_rows, labels = self._native.query(
                handle, statement, bindings
            )
        except (OverflowError, ValueError) as error:
            raise QueryError(str(error)) from error
        return Result(
            columns, rows, truncated, trace, tuple(TraceRow(*row) for row in trace_rows),
            tuple(RuleLabel(*label) for label in labels),
        )

    def schema(self) -> str:
        """Return the SQL schema for this index."""
        self._require_open()
        return self._native.schema()

    def close(self) -> None:
        """Release this session's index. Safe to call again."""
        handle = self._handle
        if handle is not None:
            self._native.close_index(handle)
            self._handle = None

    def __enter__(self) -> "Index":
        self._require_open()
        return self

    def __exit__(self, _exception_type, _exception, _traceback) -> None:
        self.close()
