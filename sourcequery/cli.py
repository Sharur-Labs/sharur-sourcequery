"""Command-line interface and SQL shell for Sourcequery."""

import argparse
import json
import math
import re
import sqlite3
import sys
from pathlib import Path

from .discovery import discover
from .sql import QueryEngine, QueryError, Result


_PARAMETER_NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_EMPTY_SQL = re.compile(r"(?:\s|;|--[^\n]*|/\*(?:(?!\*/).)*\*/)*", re.DOTALL)
_SEMICOLON = re.compile(";")
_HELP = """End each SELECT, WITH, or TRACE PARAMETER statement with a semicolon.

TRACE PARAMETER value [IN value] [TO value] [LIMIT n]
Use single-quoted strings or :NAME bindings for values.
Try TRACE PARAMETER 'name' IN 'greet' TO 'display';

.schema             Show the tables and columns
.param NAME=VALUE   Bind a value to :NAME
.params             List current bindings
.unset NAME         Remove a binding
.help               Show this help
.quit               Exit the shell"""

ParameterValue = str | int | float | None


def _parse_parameter(binding: str) -> tuple[str, ParameterValue]:
    name, separator, raw_value = binding.partition("=")
    if not separator or not _PARAMETER_NAME.fullmatch(name):
        raise ValueError("expected NAME=VALUE with a valid parameter name")
    try:
        value = json.loads(raw_value)
    except json.JSONDecodeError:
        value = raw_value
    if isinstance(value, (list, dict)):
        raise ValueError(f"parameter {name!r} must be a scalar or plain text")
    if isinstance(value, int) and not -(2**63) <= value < 2**63:
        raise ValueError(f"parameter {name!r} is outside SQLite's integer range")
    if isinstance(value, float) and not math.isfinite(value):
        raise ValueError(f"parameter {name!r} must be finite")
    if isinstance(value, str):
        try:
            value.encode("utf-8")
        except UnicodeEncodeError as error:
            raise ValueError(f"parameter {name!r} must be valid UTF-8") from error
    return name, value


def _display_cell(value: object, limit: int = 120) -> str:
    if value is None:
        return "NULL"
    if isinstance(value, bytes):
        byte_limit = (limit - 4) // 2
        suffix = "…" if len(value) > byte_limit else ""
        return f"X'{value[:byte_limit].hex()}{suffix}'"
    rendered = []
    width = 0
    raw = str(value)
    for index, character in enumerate(raw):
        fragment = character if character.isprintable() else repr(character)[1:-1]
        capacity = limit - 1 if index + 1 < len(raw) else limit
        if width + len(fragment) > capacity:
            rendered.append("…")
            break
        rendered.append(fragment)
        width += len(fragment)
    return "".join(rendered)


def _diagnostic(level: str, message: object) -> None:
    print(f"{level}: {_display_cell(message, limit=300)}", file=sys.stderr)


def _print_result(result: Result) -> None:
    if result.columns:
        rows = [tuple(_display_cell(value) for value in row) for row in result.rows]
        columns = tuple(_display_cell(name) for name in result.columns)
        widths = [max(map(len, column)) for column in zip(columns, *rows)]
        header = "  ".join(name.ljust(width) for name, width in zip(columns, widths))
        print(header.rstrip())
        print("  ".join("-" * width for width in widths))
        for row in rows:
            line = "  ".join(value.ljust(width) for value, width in zip(row, widths))
            print(line.rstrip())
    if result.truncated:
        print(f"Showing the first {len(result.rows)} rows.", file=sys.stderr)


def _handle_command(
    engine: QueryEngine, parameters: dict[str, ParameterValue], command_line: str
) -> bool:
    words = command_line.split(maxsplit=1)
    command = words[0]
    argument = words[1] if len(words) > 1 else ""
    if command == ".quit" and not argument:
        return True
    if command == ".schema" and not argument:
        print(engine.schema())
    elif command == ".help" and not argument:
        print(_HELP)
    elif command == ".param":
        name, value = _parse_parameter(argument)
        parameters[name] = value
    elif command == ".params" and not argument:
        print(json.dumps(parameters, sort_keys=True))
    elif command == ".unset" and _PARAMETER_NAME.fullmatch(argument):
        parameters.pop(argument, None)
    else:
        raise ValueError("unknown or malformed shell command. Enter .help for commands.")
    return False


def _run_shell(engine: QueryEngine, parameters: dict[str, ParameterValue]) -> int:
    interactive = sys.stdin.isatty()
    stdin = sys.stdin.buffer
    if interactive:
        print("Sourcequery. Enter .help for commands.")
    pending = ""
    failed = False

    def run(statement: str) -> None:
        nonlocal failed
        if _EMPTY_SQL.fullmatch(statement):
            return
        try:
            _print_result(engine.query(statement, parameters))
        except QueryError as error:
            _diagnostic("error", error)
            failed = True

    while True:
        if _EMPTY_SQL.fullmatch(pending):
            pending = ""
        if interactive:
            print("   ...> " if pending else "sourcequery> ", end="", flush=True)
        raw_line = stdin.readline()
        if not raw_line:
            run(pending)
            if interactive:
                print()
            break

        try:
            line = raw_line.decode("utf-8")
        except UnicodeDecodeError:
            _diagnostic("error", "shell input must be valid UTF-8")
            failed = True
            pending = ""
            continue

        if "\0" in line:
            _diagnostic("error", "statements cannot contain a NUL byte")
            failed = True
            pending = ""
            continue

        if not pending and line.lstrip().startswith("."):
            try:
                if _handle_command(engine, parameters, line.strip()):
                    break
            except ValueError as error:
                _diagnostic("error", error)
                failed = True
            continue

        appended_at = len(pending)
        pending += line
        start = 0
        for terminator in _SEMICOLON.finditer(pending, appended_at):
            end = terminator.end()
            statement = pending[start:end]
            if sqlite3.complete_statement(statement):
                run(statement)
                start = end
        pending = pending[start:]
    return int(failed and not interactive)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Query a local source directory.")
    parser.add_argument(
        "path", nargs="?", type=Path, default=Path("."), help="index root (default: .)"
    )
    parser.add_argument("-q", "--query", help="execute one statement and exit")
    parser.add_argument(
        "-p",
        "--param",
        action="append",
        default=[],
        metavar="NAME=VALUE",
        help="bind a named parameter (repeatable)",
    )
    args = parser.parse_args(argv)

    try:
        parameters = dict(_parse_parameter(binding) for binding in args.param)
    except ValueError as error:
        parser.error(_display_cell(error, limit=300))

    try:
        files = discover(args.path, lambda message: _diagnostic("warning", message))
        with QueryEngine(files) as engine:
            if args.query is None:
                return _run_shell(engine, parameters)
            _print_result(engine.query(args.query, parameters))
            return 0
    except (OSError, QueryError) as error:
        _diagnostic("error", error)
        return 1
    except KeyboardInterrupt:
        if sys.stdin.isatty():
            print()
        return 130
