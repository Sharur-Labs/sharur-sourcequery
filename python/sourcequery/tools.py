"""Named navigation operations over a local Sourcequery index.

Use IndexTools.syntax for language-specific rows and Index.query for joins.
For example, inspect Ruby keyword arguments in the Rails sample from the
Sourcequery repository root.

    from sourcequery import Index, IndexTools

    with Index("examples/rails") as index:
        tools = IndexTools(index)
        result = tools.syntax("arguments", limit=20)
        for row in result["rows"]:
            if row["keyword_key"]:
                print(row["path"], row["keyword_key"], row["text"])

Check warnings and truncation on each result. Syntax flags describe the
written code and cannot establish runtime types or execution.
"""

from collections.abc import Mapping
from dataclasses import asdict

from .index import Index

_MAX_INTEGER = 2**63 - 1
_MAX_COORDINATE = 2**31 - 1


def _text(value: str, name: str) -> str:
    if not isinstance(value, str):
        raise TypeError(f"{name} must be a string.")
    if not value or "\x00" in value:
        raise ValueError(f"{name} must be nonempty and contain no null bytes.")
    value.encode("utf-8")
    return value


def _integer(value: int, name: str, minimum: int, maximum: int = _MAX_INTEGER) -> int:
    if type(value) is not int:
        raise TypeError(f"{name} must be an integer.")
    if not minimum <= value <= maximum:
        raise ValueError(f"{name} must be between {minimum} and {maximum}.")
    return value


def _text_filter(clauses, bindings, keyword, name, value):
    if value is not None:
        clauses.append(f"{keyword} :{name}")
        bindings[name] = _text(value, name)


def _anchor(anchor, name, bindings):
    if not isinstance(anchor, Mapping):
        raise TypeError(f"{name} must be a mapping.")
    required = {"path", "line", "column"}
    keys = set(anchor)
    if not required <= keys or not keys <= required | {"symbol"}:
        raise ValueError(f"{name} requires path, line and column, with an optional symbol.")

    bindings[f"{name}_path"] = _text(anchor["path"], f"{name}.path")
    line = _integer(anchor["line"], f"{name}.line", 1, _MAX_COORDINATE)
    column = _integer(anchor["column"], f"{name}.column", 1, _MAX_COORDINATE)
    clauses = [f":{name}_path LINE {line} COLUMN {column}"]
    if "symbol" in anchor:
        bindings[f"{name}_symbol"] = _text(anchor["symbol"], f"{name}.symbol")
        clauses.append(f"SYMBOL :{name}_symbol")
    return " ".join(clauses)


class IndexTools:
    """Run named operations on an open Index owned by the caller."""

    operations = (
        "syntax",
        "arithmetic",
        "definitions",
        "overview",
        "overview_summary",
        "calls_to",
        "calls_from",
        "locate",
        "locate_line",
        "trace",
        "lifecycle",
    )

    def __init__(self, index: Index):
        if not isinstance(index, Index):
            raise TypeError("index must be a Sourcequery Index.")
        self._index = index

    def call(self, operation: str, arguments: Mapping[str, object] | None = None) -> dict:
        """Call an operation by name with its keyword arguments in a mapping."""
        if not isinstance(operation, str):
            raise TypeError("operation must be a string.")
        if operation not in self.operations:
            raise ValueError(f"Unknown Sourcequery operation {operation!r}.")
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, Mapping):
            raise TypeError("arguments must be a mapping.")
        return getattr(self, operation)(**arguments)

    def _execute(self, clauses, bindings=None) -> dict:
        result = self._index.query(" ".join(clauses), bindings)
        return {
            "columns": list(result.columns),
            "rows": [dict(zip(result.columns, row)) for row in result.rows],
            "row_count": len(result.rows),
            "truncated": result.truncated,
            "trace": result.trace,
            "labels": [asdict(label) for label in result.labels],
            "trace_rows": [asdict(row) for row in result.trace_rows],
            "warnings": list(self._index.warnings),
        }

    def _lookup(self, command, name, path, limit):
        clauses = [f"{command} :name"]
        bindings = {"name": _text(name, "name")}
        _text_filter(clauses, bindings, "FILE", "path", path)
        if limit is not None:
            clauses.append(f"LIMIT {_integer(limit, 'limit', 0)}")
        return self._execute(clauses, bindings)

    def syntax(
        self, table: str, *, path: str | None = None, limit: int | None = None
    ) -> dict:
        """Read one syntax table in file and source order.

        Use a root-relative path to select one file. Each row includes path
        and the original table columns. See Index.schema() for column types.
        IDs can be used for joins within this index.

        * For JS/TS, property_reads includes message listeners. bracket_sites
          records non_literal keys and direct factory expressions.
          jsx_bindings includes spread attributes and omits plain text.
        * For Python, python_decorators and python_defaults link to function_id.
          The latter includes mutable_literal and depends_callable. Inspect
          calls.dispatch_kind for dynamic_literal and dynamic_expr targets.
        * C/C++ functions, parameters, calls and assignments include
          preprocessor text. Check functions.return_kind for view, pointer
          and reference returns, and expressions.kind for pointer arithmetic
          and casts between signed and unsigned integers.
        * Rust functions, rust_blocks and calls record in_unsafe. Inspect
          calls.boundary_sink for boundary names or rust_arithmetic for
          operator and method sites.
        * Go calls.import_path distinguishes path from path/filepath.
          go_slices includes is_full and nullable bounds. go_spawns lists
          captured local identifiers in captures, separated by commas.
        * For Java and C#, annotations includes class and method rows grouped by
          enclosing_type. Check calls.qualified_name, calls.string_comparison
          and arguments.text for receiver and enum spellings.
        * Ruby controller_macros records callback filters as JSON arrays.
          Inspect calls.dispatch_kind for dynamic and mass_assignment,
          and arguments.keyword_key and arguments.splat for argument syntax.
        """
        table = _text(table, "table")
        if table not in (
            "functions", "parameters", "calls", "arguments", "assignments",
            "property_reads", "bracket_sites", "jsx_bindings", "python_decorators",
            "python_defaults", "expressions", "rust_arithmetic", "rust_blocks",
            "go_slices", "go_spawns", "annotations", "controller_macros",
        ):
            raise ValueError(f"Unknown syntax table {table!r}.")
        clauses = [f"SELECT f.path, t.* FROM {table} AS t"]
        if table == "arguments":
            clauses.append("JOIN calls AS c ON c.id = t.call_id")
        if table in ("parameters", "calls", "assignments", "arguments"):
            owner = "c" if table == "arguments" else "t"
            clauses.append(f"JOIN functions AS fn ON fn.id = {owner}.function_id")
            clauses.append("JOIN files AS f ON f.id = fn.file_id")
        else:
            clauses.append("JOIN files AS f ON f.id = t.file_id")
        bindings = {}
        _text_filter(clauses, bindings, "WHERE f.path =", "path", path)
        clauses.append("ORDER BY f.path, t.line, t.column, t.id")
        if limit is not None:
            clauses.append(f"LIMIT {_integer(limit, 'limit', 0)}")
        return self._execute(clauses, bindings)

    def arithmetic(self, *, path: str | None = None, limit: int | None = None) -> dict:
        """List Rust arithmetic sites, optionally limited to one file.

        Each row includes path, line, column, function_name, kind, operation
        and an expression preview. Binary +, - and * have kind "operator".
        Dot methods use "checked", "saturating" or "wrapping" and keep the
        full method name in operation. For example, call
        tools.arithmetic(path="src/math.rs", limit=10) to inspect ten sites.
        """
        clauses = ["ARITHMETIC"]
        bindings = {}
        _text_filter(clauses, bindings, "FILE", "path", path)
        if limit is not None:
            clauses.append(f"LIMIT {_integer(limit, 'limit', 0)}")
        return self._execute(clauses, bindings)

    def definitions(
        self, name: str, *, path: str | None = None, limit: int | None = None
    ) -> dict:
        """Find definitions by exact function name."""
        return self._lookup("DEFINITIONS", name, path, limit)

    def overview(
        self,
        *,
        language: str | None = None,
        path: str | None = None,
        limit: int | None = None,
        offset: int | None = None,
    ) -> dict:
        """List files and function signatures, optionally filtered and paged."""
        clauses = ["OVERVIEW"]
        bindings = {}
        _text_filter(clauses, bindings, "LANGUAGE", "language", language)
        _text_filter(clauses, bindings, "FILE", "path", path)
        if limit is not None:
            clauses.append(f"LIMIT {_integer(limit, 'limit', 0)}")
        if offset is not None:
            if limit is None:
                raise ValueError("offset requires limit.")
            clauses.append(f"OFFSET {_integer(offset, 'offset', 0)}")
        return self._execute(clauses, bindings)

    def overview_summary(self) -> dict:
        """Count indexed files, definitions, call sites and parse errors by language."""
        return self._execute(["OVERVIEW SUMMARY"])

    def calls_to(
        self, name: str, *, path: str | None = None, limit: int | None = None
    ) -> dict:
        """Find call sites by exact written callee expression."""
        return self._lookup("CALLS TO", name, path, limit)

    def calls_from(
        self, name: str, *, path: str | None = None, limit: int | None = None
    ) -> dict:
        """Find call sites by exact enclosing function name."""
        return self._lookup("CALLS FROM", name, path, limit)

    def locate(self, parameter: str) -> dict:
        """Find indexed uses of a named parameter."""
        return self._execute(["LOCATE :parameter"], {"parameter": _text(parameter, "parameter")})

    def locate_line(self, path: str, line: int) -> dict:
        """Find enclosing definitions and call arguments at a one-based line."""
        return self._execute(
            [f"LOCATE :path LINE {_integer(line, 'line', 1)}"],
            {"path": _text(path, "path")},
        )

    def trace(
        self,
        parameter: str,
        *,
        function: str | None = None,
        path: str | None = None,
        callee: str | None = None,
    ) -> dict:
        """Follow a parameter through resolved call arguments.

        Guarded C/C++ traces can include preprocessor, origin_preprocessor,
        target_preprocessor and assignment_preprocessor columns.
        """
        clauses = ["TRACE PARAMETER :parameter"]
        bindings = {"parameter": _text(parameter, "parameter")}
        _text_filter(clauses, bindings, "IN", "function", function)
        _text_filter(clauses, bindings, "FILE", "path", path)
        _text_filter(clauses, bindings, "TO", "callee", callee)
        return self._execute(clauses, bindings)

    def lifecycle(
        self,
        source: Mapping[str, object],
        *,
        destination: Mapping[str, object] | None = None,
        depth: int | None = None,
    ) -> dict:
        """Follow a value from a source anchor, optionally to a destination.

        A JS/TS property_reads row with kind "read" supplies path, line and
        column through syntax(). Pass its name as the anchor's symbol to
        distinguish the read from an argument at the same coordinates.
        C/C++ events include enclosing directives in branches.
        """
        bindings = {}
        clauses = ["LIFECYCLE FROM", _anchor(source, "source", bindings)]
        if destination is not None:
            clauses.extend(("TO", _anchor(destination, "destination", bindings)))
        if depth is not None:
            clauses.append(f"DEPTH {_integer(depth, 'depth', 1, 64)}")
        return self._execute(clauses, bindings)
