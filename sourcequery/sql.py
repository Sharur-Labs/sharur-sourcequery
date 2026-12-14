"""An in-memory SQL index for source navigation."""

from collections.abc import Iterable, Mapping
from contextlib import closing
from dataclasses import dataclass
import sqlite3
import time

from .flow import flows
from .model import SourceFile
from .trace import compile_trace


_SCHEMA = """
CREATE TABLE files (
    id INTEGER PRIMARY KEY,
    path TEXT NOT NULL UNIQUE,
    language TEXT NOT NULL,
    has_errors INTEGER NOT NULL
);

CREATE TABLE functions (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    name TEXT NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    end_line INTEGER NOT NULL
);

CREATE TABLE parameters (
    id INTEGER PRIMARY KEY,
    function_id INTEGER NOT NULL REFERENCES functions(id),
    name TEXT NOT NULL,
    position INTEGER NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    UNIQUE (function_id, position)
);

CREATE TABLE calls (
    id INTEGER PRIMARY KEY,
    function_id INTEGER NOT NULL REFERENCES functions(id),
    callee TEXT NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL
);

CREATE TABLE arguments (
    id INTEGER PRIMARY KEY,
    call_id INTEGER NOT NULL REFERENCES calls(id),
    text TEXT NOT NULL,
    position INTEGER NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    offset INTEGER NOT NULL,
    UNIQUE (call_id, position)
);

CREATE TABLE _flow_edges (
    parameter_id INTEGER NOT NULL REFERENCES parameters(id),
    argument_id INTEGER NOT NULL REFERENCES arguments(id),
    via TEXT NOT NULL
);

CREATE VIEW flows AS
SELECT
    files.path,
    files.language,
    functions.name AS function_name,
    functions.line AS function_line,
    parameters.name AS parameter,
    parameters.position AS parameter_position,
    calls.callee,
    calls.line AS call_line,
    arguments.text AS argument,
    arguments.position AS argument_position,
    _flow_edges.via,
    files.id AS file_id,
    functions.id AS function_id,
    parameters.id AS parameter_id,
    calls.id AS call_id,
    arguments.id AS argument_id
FROM _flow_edges
JOIN parameters ON parameters.id = _flow_edges.parameter_id
JOIN arguments ON arguments.id = _flow_edges.argument_id
JOIN calls ON calls.id = arguments.call_id
JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id;
""".strip()

_INDEXES = """
CREATE INDEX functions_by_file ON functions(file_id);
CREATE INDEX functions_by_name ON functions(name);
CREATE INDEX parameters_by_name ON parameters(name);
CREATE INDEX calls_by_function ON calls(function_id);
CREATE INDEX calls_by_callee ON calls(callee);
CREATE INDEX flows_by_parameter ON _flow_edges(parameter_id);
CREATE INDEX flows_by_argument ON _flow_edges(argument_id);
"""

_MAX_ROWS = 1_000
_MAX_RESULT_BYTES = 8 * 1024 * 1024
_MAX_SQL_BYTES = 100_000
_MAX_SQLITE_VALUE_BYTES = 4 * 1024 * 1024
_PROGRESS_INTERVAL = 1_000
_PROGRESS_CALLBACKS = 10_000
_QUERY_SECONDS = 2
_READ_ACTIONS = {
    sqlite3.SQLITE_SELECT,
    sqlite3.SQLITE_READ,
    sqlite3.SQLITE_FUNCTION,
    sqlite3.SQLITE_RECURSIVE,
}

SQLiteValue = str | int | float | bytes | None


class QueryError(ValueError):
    """A command could not run against the read-only index."""

    def __init__(self, message: str):
        super().__init__("".join(char if char.isprintable() else ascii(char)[1:-1] for char in message))


@dataclass(frozen=True)
class Result:
    columns: tuple[str, ...]
    rows: tuple[tuple[SQLiteValue, ...], ...]
    truncated: bool


def _authorize(action: int, _first, second, _database, _trigger) -> int:
    if action == sqlite3.SQLITE_FUNCTION and second and second.lower() == "load_extension":
        return sqlite3.SQLITE_DENY
    return sqlite3.SQLITE_OK if action in _READ_ACTIONS else sqlite3.SQLITE_DENY


def _load_index(cursor: sqlite3.Cursor, files: Iterable[SourceFile]) -> None:
    for source_file in files:
        cursor.execute(
            "INSERT INTO files(path, language, has_errors) VALUES (?, ?, ?)",
            (source_file.path, source_file.language, source_file.has_errors),
        )
        file_id = cursor.lastrowid
        for function in source_file.functions:
            cursor.execute(
                "INSERT INTO functions(file_id, name, line, column, end_line) VALUES (?, ?, ?, ?, ?)",
                (file_id, function.name, function.line, function.column, function.end_line),
            )
            function_id = cursor.lastrowid

            parameter_ids = {}
            for parameter in function.parameters:
                cursor.execute(
                    "INSERT INTO parameters(function_id, name, position, line, column) "
                    "VALUES (?, ?, ?, ?, ?)",
                    (function_id, parameter.name, parameter.position, parameter.line, parameter.column),
                )
                parameter_ids[parameter.position] = cursor.lastrowid

            argument_ids = {}
            for call in function.calls:
                cursor.execute(
                    "INSERT INTO calls(function_id, callee, line, column) VALUES (?, ?, ?, ?)",
                    (function_id, call.callee, call.line, call.column),
                )
                call_id = cursor.lastrowid
                for argument in call.arguments:
                    cursor.execute(
                        "INSERT INTO arguments(call_id, text, position, line, column, offset) "
                        "VALUES (?, ?, ?, ?, ?, ?)",
                        (
                            call_id, argument.text, argument.position,
                            argument.line, argument.column, argument.offset,
                        ),
                    )
                    argument_ids[id(call), argument.position] = cursor.lastrowid

            cursor.executemany(
                "INSERT INTO _flow_edges(parameter_id, argument_id, via) VALUES (?, ?, ?)",
                (
                    (
                        parameter_ids[flow.parameter.position],
                        argument_ids[id(flow.call), flow.argument.position],
                        " -> ".join(flow.via),
                    )
                    for flow in flows(function)
                ),
            )


def _value_size(value: SQLiteValue) -> int:
    if isinstance(value, str):
        return len(value.encode("utf-8"))
    if isinstance(value, bytes):
        return len(value)
    return 8


class QueryEngine:
    """Load parsed files and run read-only commands against their index."""

    def __init__(self, files: Iterable[SourceFile]):
        connection = sqlite3.connect(":memory:")
        try:
            connection.execute("PRAGMA foreign_keys = ON")
            connection.executescript(_SCHEMA)
            with connection, closing(connection.cursor()) as cursor:
                _load_index(cursor, files)
            connection.executescript(_INDEXES)
            connection.execute("PRAGMA query_only = ON")
            if hasattr(connection, "setlimit"):
                connection.setlimit(sqlite3.SQLITE_LIMIT_SQL_LENGTH, _MAX_SQL_BYTES)
                connection.setlimit(sqlite3.SQLITE_LIMIT_LENGTH, _MAX_SQLITE_VALUE_BYTES)
            connection.set_authorizer(_authorize)
        except BaseException:
            connection.close()
            raise
        self._connection = connection

    def __enter__(self) -> "QueryEngine":
        return self

    def __exit__(self, _exception_type, _exception, _traceback) -> None:
        self._connection.close()

    def schema(self) -> str:
        return _SCHEMA

    def query(
        self, sql: str, parameters: Mapping[str, SQLiteValue] | None = None
    ) -> Result:
        bindings: Mapping[str, SQLiteValue] = parameters or {}
        try:
            if len(sql.encode("utf-8")) > _MAX_SQL_BYTES:
                raise QueryError(f"Query must be at most {_MAX_SQL_BYTES:,} bytes.")
            trace = compile_trace(sql, bindings)
            if trace is not None:
                sql, bindings = trace
            return self._query_sql(sql, bindings)
        except QueryError:
            raise
        except (OverflowError, ValueError) as error:
            raise QueryError(str(error)) from error

    def _query_sql(self, statement: str, bindings: Mapping[str, SQLiteValue]) -> Result:
        callbacks = 0
        deadline = time.monotonic() + _QUERY_SECONDS
        budget_exceeded = False

        def progress() -> int:
            nonlocal callbacks, budget_exceeded
            callbacks += 1
            budget_exceeded = callbacks >= _PROGRESS_CALLBACKS or time.monotonic() >= deadline
            return int(budget_exceeded)

        try:
            self._connection.set_progress_handler(progress, _PROGRESS_INTERVAL)
            try:
                with closing(self._connection.execute(statement, dict(bindings))) as cursor:
                    if cursor.description is None:
                        raise QueryError("Enter a SELECT query or TRACE command.")
                    columns = tuple(column[0] for column in cursor.description)
                    rows = []
                    result_bytes = 0
                    for row in cursor:
                        result_bytes += sum(_value_size(value) for value in row)
                        if len(rows) >= _MAX_ROWS or result_bytes > _MAX_RESULT_BYTES:
                            return Result(columns, tuple(rows), truncated=True)
                        rows.append(row)
                    return Result(columns, tuple(rows), truncated=False)
            finally:
                self._connection.set_progress_handler(None, 0)
        # Python 3.10 raises sqlite3.Warning for multiple statements.
        except (sqlite3.Error, sqlite3.Warning) as error:
            if budget_exceeded:
                raise QueryError("Query exceeded the SQLite execution budget.") from error
            if "not authorized" in str(error):
                raise QueryError("Only read-only queries are allowed.") from error
            raise QueryError(str(error)) from error
