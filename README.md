# Sharur Sourcequery

Sharur Sourcequery indexes a local repository so you can find function
definitions, inspect call sites and follow named parameters into call
arguments. The native C++ CLI supports Python, JavaScript, TypeScript, TSX, C,
C++, Rust and Go.

## Live demo

[![Open in GitHub Codespaces](https://github.com/codespaces/badge.svg)](https://codespaces.new/Sharur-Labs/sharur-sourcequery/tree/sharur-sq/v02-integration?quickstart=1)

The Codespace builds the v0.2 CLI and opens the editable forwarding tour.
Once it finishes setting up, run this in the terminal. For a local v0.2
checkout, [build from source](docs/install.md#build-from-source) first.

```sh
build/sourcequery examples/forwarding
```

Paste this at the `sourcequery>` prompt to follow `name` through two calls
and the intervening aliases.

```sql
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';
```

```text
compose.js:3:1 greet(name)
└─ salutation.js:3 addSalutation(person) ← argument 1: recipient [resolved]
   at compose.js:5:12  via recipient
   └─ frame.js:1 frame(text) ← argument 1: message [terminal]
      at salutation.js:5:12  via message
```

Change `'compose.js'` to `'preview.js'` to trace the other `greet` function,
which calls `frame` directly. Type `.quit` to return to the terminal. Edit
[the tour](examples/forwarding/tour.sql) and rerun it with this command.

```sh
build/sourcequery examples/forwarding --pack examples/forwarding/tour.sql
```

## Quickstart

Install the Linux release or build and install from source using the
[installation guide](docs/install.md). Then run `sq` from any directory.
Run the examples below from the unpacked release or a source checkout.

```sh
sq examples/greetings
```

At the `sourcequery>` prompt, use `.schema` to list the tables and `.help`
to list shell commands. End queries with a semicolon and use `.quit` to exit.

```sql
OVERVIEW;
DEFINITIONS 'greet';
CALLS TO 'display';
TRACE PARAMETER 'name' IN 'greet';
```

The trace shows where `greet(name)` assigns `name` to `label` and passes
that alias into `display(label)`. Run one statement with `-q`, or
start the shell with a directory as its first argument. Without arguments,
`sq` opens the current directory.

Run several checks against one index with a query pack.

```sh
sq examples/greetings --pack examples/greetings/ci.sql --jobs 2
```

`TRACE` follows a parameter across resolved calls. This trace
starts at `greet(name)` in `compose.js`, follows `addSalutation(person)` in
`salutation.js`, and ends at `frame(text)` in `frame.js`.

```sh
sq examples/forwarding \
  -q "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js'"
```

See the [query guide](docs/querying.md) for navigation commands, named bindings,
schema joins, and the scope and stop statuses of parameter tracing.

## Follow a returned value

Open the [lifecycle example](docs/lifecycle.md) to follow a parameter into
a helper, back through a returned alias and across two branches. You can
start at a parameter, local assignment, call result or argument and select
a destination by exact file, line and UTF-8 byte column.

```sh
sq examples/lifecycle \
  -q "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'board.js' LINE 1 COLUMN 22"
```

## Reading a trace

The default tree groups each argument under its caller, as shown in the
[live demo](#live-demo). Use `.format classic` for the earlier display or
`.format tree` to switch back. The one-shot CLI accepts `--format classic`
and `--format tree`. SQL queries always return tables.

Use `LOCATE 'py/greetings.py' LINE 7;` in the greetings shell to see the
enclosing function, the call on that line and its arguments. After editing
the file, run `.reload` to update the index while keeping named bindings.

For offline migration guidance on a known API, use
`sq -q "DANGEROUS 'snprintf'"`. This works outside a checkout.

## Taint analysis and security review

Taint analysis helps developers find potential vulnerabilities by following
untrusted data to places where the program uses it. Sourcequery lets you
choose a parameter to follow and see which call arguments reference it,
including through local assignments.

`TRACE` follows local assignments in source order and continues through
modeled calls. It can miss paths or show paths that
never run. Assessing a potential vulnerability requires checking the wider
program behavior and whether the path can execute.

## Development

The [native implementation](native/) uses Tree-sitter for syntax and a
temporary SQLite index for queries. Run `make` to produce `build/sourcequery`
in the checkout. Build the tests with `make tests` and
run them with `utils/run_unit.sh` and `utils/run_smoke.sh`. The example tours
cover [native navigation](examples/greetings/navigation.sql),
[local tracing](examples/greetings/tour.sql) and
[multi-file tracing](examples/forwarding/tour.sql).

Run `make benchmark` to check the [navigation and reload comparisons](benchmarks/README.md).
The refresh fixture uses Bash and `stdbuf`.
