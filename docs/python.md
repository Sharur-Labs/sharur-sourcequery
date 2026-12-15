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
