# Sharur Sourcequery

Sharur Sourcequery indexes a local repository so you can find function
definitions, inspect call sites and follow named parameters into call
arguments. The native C++ CLI supports Python, JavaScript, TypeScript, TSX, C,
C++, Rust and Go.

## Quickstart

For the Linux binary, see the [installation guide](docs/install.md).

Build with a C compiler, a C++17 compiler, GNU make, the SQLite and libedit
development libraries, and `curl`, `sha256sum` and `tar` to fetch and
verify the pinned Tree-sitter sources. On Debian or Ubuntu, install
`libsqlite3-dev` and `libedit-dev`.

```sh
make
build/sourcequery examples/greetings
```

At the `sourcequery>` prompt, use `.schema` to list the tables and `.help`
to list shell commands. End queries with a semicolon and use `.quit` to exit.

```sql
OVERVIEW;
CALLS TO 'display';
CALLS FROM 'greet' FILE 'js/greetings.js';
TRACE PARAMETER 'name' IN 'greet' FILE 'js/greetings.js';
```

`OVERVIEW` lists indexed paths with function and parameter names. Press
Tab in the interactive shell to complete commands, paths and indexed names.
Use `OVERVIEW SUMMARY` for counts by language. `CALL TO` and `CALL FROM`
also work as short forms of `CALLS TO` and `CALLS FROM`.

The [input greeting example](examples/input-greeting/) follows a command-line
argument to a printing call and browser input to a text display helper.
Its query pack includes a control that should report no observed path.

The trace shows where `greet(name)` assigns `name` to `label` and passes
that alias into `display(label)`. Run one statement with `-q`, or
start the shell with a directory as its first argument. Without arguments,
`build/sourcequery` opens the current directory.

Run several checks against one index with a query pack.

```sh
build/sourcequery examples/greetings --pack examples/greetings/ci.sql --jobs 2
```

Supply `DEPTH` to follow a parameter across resolved calls. This trace
starts at `greet(name)` in `compose.js`, follows `addSalutation(person)` in
`salutation.js`, and ends at `frame(text)` in `frame.js`.

```sh
build/sourcequery examples/forwarding \
  -q "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' DEPTH 2"
```

See the [query guide](docs/querying.md) for navigation commands, named bindings,
schema joins, and the scope and stop statuses of parameter tracing.

## Follow a returned value

Open the [lifecycle example](docs/lifecycle.md) to follow a parameter into
a helper, back through a returned alias and across two branches. You can
start at a parameter, local assignment, call result or argument and select
a destination by exact file, line and UTF-8 byte column.

```sh
build/sourcequery examples/lifecycle \
  -q "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'board.js' LINE 1 COLUMN 22"
```

## Reading a trace

The default tree groups each argument under its caller. On the forwarding
example above, the two indented calls form a path across three files.

```text
compose.js:3:1 greet(name)
└─ salutation.js:3 addSalutation(person) ← argument 1: recipient [resolved]
   at compose.js:5:12  via recipient
   └─ frame.js:1 frame(text) ← argument 1: message [terminal]
      at salutation.js:5:12  via message
```

Use `.format classic` for the earlier display or `.format tree` to switch
back. The one-shot CLI accepts `--format classic` and `--format tree`.
SQL queries always return tables.

Use `LOCATE ':name';` in the greetings shell to see each indexed use of the
parameter `name`, including which call argument uses it and any local aliases.
Use `LOCATE 'py/greetings.py' LINE 7;` to see the
enclosing function, the call on that line and its arguments. After editing
the file, run `.reload` to update the index while keeping named bindings.

For offline migration guidance on a known API, use
`build/sourcequery -q "DANGEROUS 'snprintf'"`. This works outside a checkout.

## Taint analysis and security review

Taint analysis helps developers find potential vulnerabilities by following
untrusted data to places where the program uses it. Sourcequery lets you
choose a parameter to follow and see which call arguments reference it,
including through local assignments.

`TRACE` follows local assignments in source order and can continue through
modeled calls when you supply `DEPTH`. It can miss paths or show paths that
never run. Assessing a potential vulnerability requires checking the wider
program behavior and whether the path can execute.

## Development

The [native implementation](native/) uses Tree-sitter for syntax and a
temporary SQLite index for queries. Build the tests with `make tests` and
run them with `utils/run_unit.sh` and `utils/run_smoke.sh`. The example tours
cover [native navigation](examples/greetings/navigation.sql),
[local tracing](examples/greetings/tour.sql) and
[multi-file tracing](examples/forwarding/tour.sql).

The [legacy C++ prototype options](docs/cpp-prototype.md) are available
through the same executable. Put a legacy option such as `--input-dir`
or `--host` first to use its argument parser. Use `--help` for the query CLI.

Run `make benchmark` to check the [navigation and reload comparisons](benchmarks/README.md).
The refresh fixture uses Bash and `stdbuf`.
