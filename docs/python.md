# Python bindings

Sourcequery provides a CPython 3.10+ package for opening a local source
directory and querying the same native index used by the CLI. To build and
install it from a source checkout on Linux, use the [native build
dependencies](install.md#build-from-source) and CPython development
headers. On Debian or Ubuntu, the system interpreter's headers are in
`python3-dev`.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
```

Run these commands from the checkout. With the virtual environment
active, you can import the package from the checkout or any other
working directory.
The build downloads and verifies the pinned Tree-sitter sources and links
against SQLite. To build a wheel for another environment with the same
CPython ABI, platform and native runtime libraries, run
`python -m pip wheel --no-deps . -w dist`. For local development,
`make python PYTHON=python` builds the extension in `python/sourcequery`.
Set `PYTHONPATH=python` when running the package directly from the checkout.

```sh
make python PYTHON=python
PYTHONPATH=python python -m unittest discover -s tests/python
```

## Query an index

```python
from sourcequery import Index

with Index("examples/greetings") as index:
    lookup = index.query(
        """
        SELECT files.path, functions.name, functions.line
        FROM functions
        JOIN files ON files.id = functions.file_id
        WHERE functions.name = :name
        ORDER BY files.path, functions.line
        """,
        {"name": "greet"},
    )
    print(lookup.columns)
    for path, name, line in lookup.rows:
        print(f"{path}:{line} {name}")

    coverage = index.query("SELECT language, COUNT(*) FROM files GROUP BY language")
    print(coverage.rows)
```

`Index` accepts a directory path, including `pathlib.Path`, and scans
it at construction. Reuse it for multiple queries against that snapshot.
Open a new index to pick up source changes. The context manager closes the
session even if the block raises. Call `index.close()` for explicit cleanup.
Queries on one index are serialized across threads.

`index.query(statement, parameters=None)` accepts one read-only SQL
statement or a native query command. Bind values with a mapping whose keys
omit the SQL prefix, as shown above. Positional SQL parameters are rejected.
Bindings and results support `None`, signed 64-bit integers, floats,
UTF-8 text and `bytes`.

The returned `Result` has `columns` and `rows` tuples in query order.
`truncated` indicates that execution reached a native result limit.
For built-ins, `labels` contains matching repository `.sq` rules as
`RuleLabel` records with one-based row numbers, rule names, messages and
source coordinates. The named tools expose those records as dictionaries.
For TRACE, `trace` is true and `trace_rows` holds a `TraceRow` for each
row, with origin ID, origin line and column, call column, argument ID path
and parent chain. Results remain available after closing the index.

`index.schema()` returns the SQL schema. `index.warnings` is a tuple of
discovery diagnostics about skipped paths. The `files.has_errors` column
identifies indexed files with partial parses. Invalid statements and
queries on closed indexes raise `sourcequery.QueryError`. An inaccessible
root raises `OSError`.

See the [query guide](querying.md) for supported queries and the schema's
source navigation tables.

## Navigate with named operations

`IndexTools` uses the same index snapshot for each operation. Call methods
directly or use `call(operation, arguments)` with the keyword arguments in
a mapping. `IndexTools.operations` lists the accepted operation names. The
caller owns the underlying `Index` and can use its context manager for cleanup.

This example finds the definitions of `greet`, uses one result to inspect
its file and call sites, then traces the `name` parameter from that definition.

```python
import json

from sourcequery import Index, IndexTools

with Index("examples/forwarding") as index:
    tools = IndexTools(index)
    matches = tools.call("definitions", {"name": "greet"})
    definition = next(row for row in matches["rows"] if row["path"] == "compose.js")
    path = definition["path"]
    function = definition["function_name"]

    signatures = tools.overview(path=path)
    print(signatures["rows"])
    print(tools.calls_from(function, path=path)["rows"])
    trace = tools.call("trace", {"parameter": "name", "function": function, "path": path})
    print(json.dumps(trace, indent=2))
```

| Operation | Required arguments | Optional keyword arguments |
| --- | --- | --- |
| `syntax` | `table` | `path`, `limit` |
| `arithmetic` | | `path`, `limit` |
| `definitions` | `name` | `path`, `limit` |
| `overview` | | `language`, `path`, `limit`, `offset` |
| `overview_summary` | | |
| `calls_to` | `name` | `path`, `limit` |
| `calls_from` | `name` | `path`, `limit` |
| `locate` | `parameter` | |
| `locate_line` | `path`, `line` | |
| `trace` | `parameter` | `function`, `path`, `callee` |
| `lifecycle` | `source` | `destination`, `depth` |

See the [language table guide](agent-tool.md#choose-a-table) for
`tools.syntax("property_reads")` and other accepted tables.
`tools.arithmetic(path="math.rs")` includes both the Rust arithmetic sites
and any matching rule labels.

Text filters take exact, nonempty strings without null bytes. Use paths
relative to the index root, with forward slashes. `calls_to` and the `callee`
filter on `trace` use the callee expression as written in the source.
`limit` and `offset` take nonnegative integers. `offset` requires `limit`.
`locate_line` takes a one-based source line. `locate` takes a parameter name
as it is written in the source.

The lifecycle operation accepts anchor mappings with `path`, `line`,
`column` and an optional `symbol`. Lines and UTF-8 byte columns start at one.
Omit `destination` to see reachable events or pass a second anchor to check
whether the model can reach it. `depth` accepts integers from 1 through 64
and defaults to 32. See the [lifecycle guide](lifecycle.md) for anchor kinds
and result statuses.

```python
with Index("examples/lifecycle") as index:
    walk = IndexTools(index).lifecycle(
        {"path": "app.js", "line": 4, "column": 25, "symbol": "title"},
        destination={"path": "board.js", "line": 1, "column": 22, "symbol": "item"},
    )
    print(walk["rows"][0]["destination"])
```

Each operation returns a JSON-serializable dictionary. `columns` lists the
fields in query order. `rows` contains a dictionary per result row, and
`row_count` gives the number of returned rows. `truncated` reports native
result caps. An explicit `limit` can return fewer rows with `truncated` set
to false. `trace` identifies trace results, whose `trace_rows` contains one
metadata dictionary per row in the same order. `warnings` lists the index's
discovery warnings. Use `overview_summary` for indexed file counts and parse
error counts.

Missing, unexpected or incorrectly typed arguments raise `TypeError`.
Unknown operations and invalid argument values raise `ValueError`. Native
query errors, including missing lifecycle anchors and queries against a
closed index, raise `QueryError`.
