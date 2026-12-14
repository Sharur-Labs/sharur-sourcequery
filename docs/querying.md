# Querying a local repository

Install Sourcequery from the checkout with `python -m pip install -e .`,
using Python 3.10 or later. Open a local directory with `sourcequery PATH`
or `python -m sourcequery PATH`. The default directory is `.`.

Each invocation builds an in-memory index from source files. The index uses
relative paths with forward slashes and supports Python, JavaScript (including
JSX), TypeScript, TSX, C, C++, Rust and Go. Extension matching is
case-insensitive. Ambiguous `.h` headers use the C++ parser. Sourcequery skips
symlinks inside the index root and directories named `.git`, `.hg`, `.svn`,
`.venv`, `venv`, `__pycache__`, `build`, `dist`, `node_modules` or
`target`. The scan is based on these directory and extension rules. It
reports and skips unreadable files, files larger than 4 MiB and source or
paths with invalid UTF-8. Reopen the directory to index edits.

## Look up definitions and callers

The shell accepts read-only SQLite `SELECT` and `WITH` statements. Use
`.schema` to inspect the available columns. Enter a complete statement with a
semicolon or continue it over multiple lines. You can run one statement with
`-q`/`--query` or feed multiple UTF-8 statements into standard input.

```sh
sourcequery examples/greetings < examples/greetings/tour.sql
```

List function definitions by name.

```sql
SELECT files.path, functions.line, functions.name
FROM functions
JOIN files ON files.id = functions.file_id
WHERE functions.name = 'greet'
ORDER BY files.path, functions.line;
```

Find call sites for an exact callee expression and the enclosing function.

```sql
SELECT files.path, calls.line, functions.name AS caller, calls.callee
FROM calls
JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id
WHERE calls.callee = 'display'
ORDER BY files.path, calls.line;
```

Calls store their callee expression as written, such as `display` or
`console.log`. Name searches may return several definitions or call sites
because the index does not resolve imports, types or runtime dispatch.

## Follow a named parameter into call arguments

```text
TRACE PARAMETER value [IN value] [TO value] [LIMIT n]
```

Values are single-quoted strings or named bindings such as `:parameter`.
`IN` filters by exact function name, `TO` filters by exact callee expression
and `LIMIT` accepts a nonnegative integer. For example,
`TRACE PARAMETER 'name' IN 'greet' TO 'display';` shows where a call to
`display` receives an argument based on `greet`'s `name` parameter. It
returns the path, function, parameter, aliases, callee, argument position,
argument text and call line from `flows`.

Use repeatable `--param NAME=VALUE` options to provide values in scripts.
The shell accepts the same syntax with `.param NAME=VALUE`. Use `.params`
to view bindings and `.unset NAME` to clear one. Numbers, booleans, `null`
and JSON-quoted strings are decoded as scalar values. Plain text such as
`greet` binds as a string.

```sh
sourcequery examples/greetings --param parameter=name --param caller=greet \
  -q 'TRACE PARAMETER :parameter IN :caller'
```

For custom filtering and projection, set the bindings in the shell and query
the same data with SQL.

```text
.param parameter=name
.param caller=greet
SELECT path, function_name, parameter, call_line, callee, argument, via
FROM flows
WHERE parameter = :parameter AND function_name = :caller
ORDER BY path, call_line, argument_position;
```

### Scope of the index

Sourcequery indexes named function and method definitions and the explicit
calls they contain. Top-level calls are outside the index. Calls in nested
anonymous functions have no call rows for the enclosing function.
Destructured formal parameters can leave gaps in the indexed parameter
positions. Parsed files with syntax errors may contain an incomplete index.
Check `files.has_errors` to identify them.

The tracer follows parameter references and recognized local assignments in
source order within each function. This includes direct arguments and alias
chains such as `label = name` followed by `display(label)`. Branches and
loops can lead to extra or missing matches because the tracer works from
source order. Rust `match` arm pattern and guard bindings are outside the
modeled local scopes. The tracer does not infer parameter references through
return values, runtime dispatch, destructuring, member or subscript mutation,
or the results of calls. Calls nested inside an argument get their own call
rows. Macro expansion and cross-function propagation are outside the trace.

## Schema

| Table | Important columns |
| --- | --- |
| `files` | `id`, `path`, `language`, `has_errors` |
| `functions` | `id`, `file_id`, `name`, `line`, `column`, `end_line` |
| `parameters` | `id`, `function_id`, `name`, `position`, `line`, `column` |
| `calls` | `id`, `function_id`, `callee`, `line`, `column` |
| `arguments` | `id`, `call_id`, `text`, `position`, `line`, `column`, `offset` |
| `flows` | `path`, `language`, `function_name`, `function_line`, `parameter`, `parameter_position`, `callee`, `call_line`, `argument`, `argument_position`, `via`, `file_id`, `function_id`, `parameter_id`, `call_id`, `argument_id` |

IDs apply to a single index. Lines, byte columns and parameter or argument
positions start at 1. An argument's `offset` starts at byte 0 of the file.
`flows` has one row per parameter and matching argument. `via` is empty for
direct references and lists recognized aliases separated by ` -> ` for
indirect references. When several paths exist, the tracer reports a shortest
one, breaking ties by reference order in the expression.

The engine accepts statements up to 100,000 UTF-8 bytes. During query
execution it checks two limits, two seconds of elapsed time and roughly
ten million SQLite virtual machine instructions. When Python exposes
SQLite's limit API, SQLite values and encoded rows are limited to 4 MiB.

The shell returns up to 1,000 rows and 8 MiB of result values per
statement. It reports result truncation on standard error, abbreviates
cells longer than 120 characters with `…` and escapes control characters.
Add `WHERE`, `ORDER BY` and `LIMIT` to narrow large results.

## Run the Python tests

```sh
python -m unittest discover -s tests/python
```
