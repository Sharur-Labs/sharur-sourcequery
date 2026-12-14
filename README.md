# Sharur Sourcequery

Sharur Sourcequery indexes a local repository so you can find function
definitions, inspect call sites and follow named parameters into call
arguments. The Python CLI supports Python, JavaScript, TypeScript, TSX, C,
C++, Rust and Go.

## Python quickstart

Install with Python 3.10 or later and open the included example repository.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -e .
sourcequery examples/greetings
```

At the `sourcequery>` prompt, use `.schema` to list the tables and `.help`
to list shell commands. End queries with a semicolon and use `.quit` to exit.

```sql
SELECT language, count(*) AS files FROM files GROUP BY language;
TRACE PARAMETER 'name' IN 'greet';
```

The trace shows where `greet(name)` assigns `name` to `label` and passes
that alias into `display(label)`. To run the same trace from a script, use
`sourcequery examples/greetings -q "TRACE PARAMETER 'name' IN 'greet'"`.
Run against your code by passing its directory as the first argument.

See the [Python query guide](docs/querying.md) for schema joins, named bindings
and the scope of parameter tracing.

## Taint analysis and security review

Taint analysis helps developers find potential vulnerabilities by following
untrusted data to places where the program uses it. Sourcequery lets you
choose a parameter to follow and see which call arguments reference it,
including through local assignments.

`TRACE` works within a single function in source order. It can miss paths or
show paths that never run. Check the surrounding control flow, validation and
callee behavior before drawing a security conclusion. A match alone cannot
establish a vulnerability.

## Development

The [Python package](sourcequery/) uses Tree-sitter for syntax and an
in-memory SQLite index for queries. After installation, run the tests with
`python -m unittest discover -s tests/python`. The tests include a
[guided tour](examples/greetings/tour.sql) of the eight example files.

The [C++ prototype](docs/cpp-prototype.md) has its own build, tests and
command-line options. Its executable, `build/sourcequery`, walks directories
and prints configuration. Use the Python command above for the query shell.
