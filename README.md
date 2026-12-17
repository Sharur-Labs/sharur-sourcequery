# Sharur Sourcequery

Sharur Sourcequery indexes a local repository so you can find function
definitions, inspect call sites and follow named parameters into call
arguments. The native C++ CLI supports Python, JavaScript, TypeScript, TSX, C,
C++, Rust, Go, [Java](docs/languages/java.md), [C#](docs/languages/csharp.md)
and [Ruby, including Rails application code](docs/languages/rails.md).

## v0.4 development

The [agent guide](docs/agent-tool.md#inspect-language-syntax-in-v04) lists the
new language tables, direct property anchors for LIFECYCLE, and Rust
arithmetic predicates for `*.sq` rules. The CLI, query packs, WebAssembly
build and [Python bindings](docs/python.md) share the same native index.

## v0.3 workspace

The optional [Qt desktop workspace](gui/README.md) adds a repository tree,
a [zoomable code map](gui/README.md#code-map) and source previews.
The [GRAPH commands](docs/querying.md#explore-the-code-graph) expose the same
call relationships as tables or paged JSON. The [Python tools](docs/python.md) expose
named operations over the native index. See the [integration plan](docs/v0.3.md)
for current scope and verification.

## Live demo

[**Open the Sourcequery playground →**](https://sharur.ai/projects/sourcequery/)

Try `sq` in your browser without a sign-in, install or compute credits.
The C++ engine runs locally using WebAssembly. The examples, edits and
queries stay in your tab. Reloading the page clears edits.

Press Tab in the query editor to complete a command or an indexed name.
Use Alt+Up and Alt+Down to recall queries for the current example.
Try `OVERVIEW;` for function signatures, `OVERVIEW SUMMARY;` for language
totals, or `LOCATE ':name';` for the places a parameter is used.

Choose **Parameter forwarding** to follow `name` from `greet` through two
calls. Select a file location in the result to jump to the source.

```sql
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';
```

The CLI shows where each parameter is declared, where a local alias
is assigned and which argument reaches the next function.

```text
compose.js:3:1 greet(name)
   parameter name at compose.js:3:16
└─ salutation.js:3 addSalutation(person) ← argument 1: recipient [resolved]
   at compose.js:5:12  via recipient
   assigned recipient at compose.js:4:11
   argument at compose.js:5:26 → parameter person at salutation.js:3:31
   └─ frame.js:1 frame(text) ← argument 1: message [terminal]
      at salutation.js:5:12  via message
      assigned message at salutation.js:4:11
      argument at salutation.js:5:18 → parameter text at frame.js:1:23
```

Change `'compose.js'` to `'preview.js'` and select **Run query** to see the
shorter path. Switch to **Agenda labels** to edit a rule in `navigation.sq`,
or use **Try a query** to explore the current example.

To run the same [forwarding tour](examples/forwarding/tour.sql) from
a [local build](docs/install.md#build-from-source), use the CLI.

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

## Try the new languages

Each tour runs against a small checkout and prints the call sites and
parameter handoffs it finds. You can run these from the repository root
without a JVM, the .NET SDK or a running Rails application.

| Run a tour | What to look for |
| --- | --- |
| `sq examples/java --pack examples/java/tour.sql` | A [Java](docs/languages/java.md) alias passes through `this.render` to an imported formatter. |
| `sq examples/rails --pack examples/rails/tour.sql` | A [Rails controller](docs/languages/rails.md) passes a positional argument and a keyword argument to a service. |
| `sq examples/csharp --pack examples/csharp/tour.sql` | A [C#](docs/languages/csharp.md) named argument binds to a formatter parameter in another file. |

## Label query results with repository rules

The [agenda tour](examples/agenda/README.md) follows a title through three
JavaScript files. This [rule](examples/agenda/rules/navigation.sq) labels the
formatter when a call crosses files and the next handoff calls `formatCaption`.

```sql
RULE 'caption-sequence'
  WHEN BUILTIN = 'TRACE' AND PATH = 'agenda.js' AND CROSSES_MODULE = TRUE
  THEN PATH = 'caption.js' AND CALLEE = 'formatCaption'
  EMIT 'The title crosses into the caption module and reaches the formatter';
```

Sourcequery picks up `*.sq` files under the indexed directory on startup
and on `.reload`. Try the same query in the shell or pass it to `sq` in CI.

```sh
sq examples/agenda -q :query --param query="TRACE PARAMETER 'title' IN 'buildCard'" \
  --strict --status-json
```

The second row gets a label at `caption.js:7:12`. Each `THEN` follows one
visible parent-to-child link. Try the [LIFECYCLE example](examples/lifecycle/tour.sql)
to follow an assignment into a return. The [rule grammar](docs/rules.md)
also covers named inputs, definitions, source locations and calls.

## Query the native engine from Python

From a source checkout with the [build dependencies](docs/python.md)
installed, run `python -m pip install .` in a virtual environment.
Open the index once and reuse it for multiple statements.

```python
from sourcequery import Index

with Index("examples/agenda") as index:
    print(index.query("DEFINITIONS :name", {"name": "buildCard"}).rows)
    print(index.query("CALLS FROM 'buildCard'").rows)
```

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

Use `LOCATE ':name';` in the greetings shell to see each indexed use of the
parameter `name`, including which call argument uses it and any local aliases.
Use `LOCATE 'py/greetings.py' LINE 7;` to see the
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
