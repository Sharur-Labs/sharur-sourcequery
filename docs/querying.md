# Querying a local repository

Build Sourcequery from the checkout with `make` using a C compiler, a
C++17 compiler and the SQLite and libedit development packages. Open a local
directory with `build/sourcequery PATH`. The default directory is `.`. Use
`build/sourcequery --help` to see the query options.

The shell and source queries build a temporary index from source files. The index uses
relative paths with forward slashes and supports Python, JavaScript (including
JSX), TypeScript, TSX, C, C++, Rust, Go, Java, Ruby and C#. Extension matching is
case-insensitive. Ambiguous `.h` headers use the C++ parser. Sourcequery skips
symlinks inside the index root and directories named `.git`, `.hg`, `.svn`,
`.venv`, `venv`, `__pycache__`, `build`, `dist`, `node_modules` or
`target`. The scan is based on these directory and extension rules. It
reports and skips unreadable files and source or paths with invalid UTF-8.
Source files can exceed 4 MiB. The source-size limit is 2 GiB minus 2 bytes
on platforms with 32-bit integers, so byte offsets and one-based source
positions fit in the index. Use `.reload` at the shell prompt to index edits.
It rescans the original directory and keeps named bindings. If the rebuild
fails, the shell reports the error and keeps the previous index available.

The shell reuses up to four complete builtin responses of at most 32 KiB
each for identical commands up to 2 KiB. Dot commands clear those responses,
including changes to bindings, display format or the index. SQL statements
always run again.

In an interactive terminal, press Tab to complete query keywords and dot
commands. Try `LOC` for `LOCATE`, `OVERVIEW S` for `OVERVIEW SUMMARY` or
`CALLS TO ` to see callee names from the current index. Text values such as
relative paths and function names are inserted with single quotes. Type `:` in
a text value position to complete a named text binding. For `LOCATE`, a prefix
like `':na` completes an indexed parameter name. Type a longer prefix to narrow
the suggestions on a large index.

Long input wraps across rows in an interactive terminal. Use Left and Right
to edit text, Ctrl+A and Ctrl+E to move to the start and end of the line, and Up
and Down to recall previous input. History includes continuation lines and is
available for the current session. Ctrl+D on an empty line closes the shell.
Terminals with `TERM=dumb` use plain line input.

The CLI also reads [repository rules](rules.md) from `*.sq` files under the
index root. For a remote repository, check it out first and run `sq` against
the working tree. The same discovery step runs in CI, in the shell and
with `-q`.

## Run a statement from a parameter

Use `-q :NAME` when a `--param NAME=VALUE` argument supplies the complete
statement. Pass the parameter before or after `-q`. Its value must be text.
Named parameters inside the statement still bind values in the usual way.
This form also works with repeated `-q`, `--status-json` and `--strict`.

```sh
build/sourcequery examples/greetings -q :query \
  --param query="DEFINITIONS :symbol" --param symbol=greet
```

## Run a query pack

Use `--pack FILE` to run a UTF-8 script and label each result with its
query number, script path and starting line. The pack accepts multiline
statements, SQL comments and quotes. Separate queries with semicolons.
The final statement can end at EOF. Dot commands such as `.reload`,
`.format` and `.param` belong to the interactive shell.

```sh
build/sourcequery examples/greetings --pack examples/greetings/ci.sql --jobs 2
```

Repeat `-q` or mix it with `--pack` to add queries in command-line order.
Use `--param` to supply named bindings for the whole batch. All indexed
queries use the same index generation, and `--jobs 1` through `--jobs 8`
controls concurrency. Results and diagnostics are printed in input order
regardless of scheduling. A single `-q` keeps its usual unlabeled output.

Each result reports `ok`, `error`, or `truncated` and successful results
include a row count. A failed query emits its labeled diagnostic and the
remaining queries still run. The process exits with status 1 when a query
fails, or when a pack cannot be read or parsed. Successful queries can
return zero rows. The included pack reports index coverage and partial
files alongside definition and call lookups so that those empty results
can be interpreted in context. A pack file can contain up to 1 MiB of
SQL, and a batch can contain up to 256 statements.

Use `--strict` to also fail a batch when the index has no source files,
parsing reported errors, discovery warned about skipped sources, or the
engine truncated a result.
Requested query limits still apply. The batch prints its available results
even when strict checks fail.

```sh
build/sourcequery examples/greetings --pack examples/greetings/ci.sql \
  --jobs 2 --strict --status-json
```

`--status-json` writes JSON Lines to stdout. The first record has
`type: "coverage"` and reports indexed files, files with parse errors,
discovery warnings and whether coverage is complete. Each following record
has `type: "query"`, a stable `id`, a 1-based `index`, `source` and
`line` when read from a pack, a `status`, and a row count. Query errors
include error text and a null row count. Matches from repository rules add a
`labels` array to the query record. Human tables remain the default without `--status-json`, and
diagnostics go to stderr in both modes.

Place a `-- id: name` comment before a statement to give it a stable ID
even if the script is reordered. IDs must be unique in a batch and use
up to 64 letters, digits, dots, underscores or hyphens. Queries without
explicit IDs get `query-1`, `query-2` and so on in input order.

## Look up definitions and call sites

The shell accepts read-only SQLite `SELECT` and `WITH` statements. Use
`.schema` to inspect the available columns. Enter a complete statement with a
semicolon or continue it over multiple lines. You can run one statement with
`-q`/`--query` or feed multiple UTF-8 statements into standard input.

```sh
build/sourcequery examples/greetings < examples/greetings/navigation.sql
```

`OVERVIEW` lists the indexed files and their function signatures. Each
definition has one row with its path, language, line, byte column, name
and parameter names in declaration order. `()` identifies a function with
no indexed parameters. A file with no indexed definitions has one row with
its path and language and `NULL` values for the definition fields. Rows are
ordered by path, line and byte column.

```text
OVERVIEW [LANGUAGE value] [FILE value] [LIMIT n [OFFSET n]]
OVERVIEW SUMMARY
```

`LANGUAGE` and `FILE` match the exact indexed language and index-relative
path. `LIMIT` bounds the number of rows, and `OFFSET` skips rows after
filtering and ordering. Both accept nonnegative integers. The engine caps
each result at 1,000 rows and 8 MiB. For example, page with `OVERVIEW LIMIT
100` and then `OVERVIEW LIMIT 100 OFFSET 100` against the same index.

With `examples/forwarding` open, `OVERVIEW FILE 'compose.js';` lists `greet`
with parameter `(name)`. Use those values in the next query.

```sql
OVERVIEW FILE 'compose.js';
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';
```

`OVERVIEW SUMMARY` shows the file, definition, call-site and parse-error
file counts for each indexed language. The forwarding example has four
JavaScript files, four definitions, three call sites and no files with
parse errors.

These commands accept the same single-quoted values and named text bindings
as `TRACE`.

```text
DEFINITIONS value [FILE value] [LIMIT n]
CALLS TO value [FILE value] [LIMIT n]
CALLS FROM value [FILE value] [LIMIT n]
```

`DEFINITIONS` lists every indexed definition with the exact function name.
Each row has the path, start line and byte column, end line, and function
name. In the forwarding example, `DEFINITIONS 'greet';` returns definitions
in both `compose.js` and `preview.js`.

`CALLS TO` selects call sites by exact written callee expression. In the
forwarding example, `CALLS TO 'frame';` returns the sites in `preview.js`
and `salutation.js`. `CALLS FROM` selects call sites by the exact name of
their enclosing function. `CALLS FROM 'greet' FILE 'compose.js';` returns
the call to `addSalutation` at `compose.js:5:12`. Both forms return one
row per call site, even for calls with no arguments or several arguments.
`CALL TO` and `CALL FROM` are aliases for their plural forms.
Each row has the path, line and byte column of the call, its caller and
its written callee expression. A query for `console.log` matches that
spelling in the greetings example. A query for `log` returns no matches.
These commands can match the same spelling at unrelated sites and leave
aliases as written. Use `argument_links` or `TRACE` to inspect
supported argument-to-parameter links.

`FILE` selects the exact index-relative path holding the definition or call
site. Paths must contain at least one character and be free of null bytes.
Rows are ordered by path, line and byte column. `LIMIT` takes a nonnegative
integer and bounds the number of rows returned.

Use SQL to customize the result. For example, this query projects the
location and name of each `greet` definition.

```sql
SELECT files.path, functions.line, functions.name
FROM functions
JOIN files ON files.id = functions.file_id
WHERE functions.name = 'greet'
ORDER BY files.path, functions.line;
```

## Explore the code graph

Start with the definitions, then follow their IDs. Run the following from
the project root with a v0.3 build. In the REPL, terminate statements with
a semicolon.

```sh
build/sourcequery examples/forwarding -q "GRAPH FUNCTIONS JSON"
build/sourcequery examples/forwarding -q "GRAPH CALLS FROM 1 HOPS 2"
```

In this fixture, `greet` in `compose.js` has ID 1. It calls `addSalutation`
in `salutation.js`, which calls `frame` in `frame.js`. A second `greet`
in `preview.js` has a different ID. IDs are one-based and local to the
indexed snapshot. Refresh the lookup after a reload or source edit.

```sql
GRAPH FILES;
GRAPH FUNCTIONS FILE 'compose.js';
GRAPH CALLS;
GRAPH CALLS FROM 1 HOPS 2;
GRAPH CALLS TO 2 HOPS 2;
GRAPH CALLS AROUND 4 HOPS 2 JSON;
```

| View | Returned records |
| --- | --- |
| `GRAPH` or `GRAPH FILES` | One per indexed file, including files with no definitions. Includes file ID, relative path, language, function and call counts and a parse error flag. |
| `GRAPH FUNCTIONS` | A definition ID, file ID, relative path, name and one-based source coordinates. Optional `FILE` matches an exact index-relative path. Methods and functions share this view. |
| `GRAPH CALLS` | One row per call site with caller and target function IDs, callee spelling, relative path, line, UTF-8 byte column, resolution status and hop. Unfocused rows have hop 1. |
| `GRAPH CALLS FROM id` or `TO id` | Outgoing or incoming sites in breadth-first order. Cycles terminate. Repeated calls at distinct coordinates stay separate. |
| `GRAPH CALLS AROUND id` | The [Code map](../gui/README.md#code-map) neighborhood. Follow links in either direction, then return directed sites between the reached functions in snapshot order. A call's hop is the larger endpoint distance, with a minimum of one. |

The three focused forms take `HOPS n` with a default of one. Calls that
lack a unique static definition have a null target and a status of
`unresolved`, `ambiguous` or `unsupported`. They are present in unfocused
and forward output and for reached callers in `AROUND`, where their hop
uses the caller's distance. They do not introduce a guessed edge.
Zero-argument calls can be resolved. Use `TRACE` to follow the value of
a parameter through handoffs.

### Read a graph from an agent

Append `JSON` for one JSON object per successful statement. The following
command requests one site from a two-hop walk.

```sh
build/sourcequery examples/forwarding -q "GRAPH CALLS FROM :id HOPS 2 LIMIT 1 JSON" --param id=1
```

```json
{"rows":[{"caller_id":1,"target_id":4,"callee":"addSalutation","path":"compose.js","line":5,"column":12,"status":"resolved","hop":1}],"next_offset":1}
```

- Every view accepts `LIMIT n [OFFSET n]` before `JSON`. The default page
  size is 100, with a maximum of 1,000. Offset is zero-based. Repeat the
  same query using the returned `next_offset` until it is null. For this
  example, the second page uses `LIMIT 1 OFFSET 1 JSON`.
- Join `caller_id` and non-null `target_id` to `function_id`. Keep isolated
  definitions and files even when no call refers to them. A full export
  uses all pages of the three unfocused views on the same snapshot.
- Use integer bindings for IDs, page sizes, offsets and hop counts. Pass
  paths as text. A mixed pack can also produce human-readable output.
  Use all-JSON graph statements for a stream of JSON objects. Check stderr
  and the exit status for errors.
- `--status-json` emits query status records instead of graph rows. A page
  with more results has truncated status and counts as incomplete under
  `--strict`. Leave strict mode off when intentionally paging.
- A single standalone CLI `-q 'GRAPH ...'` reads the parsed snapshot directly.
  Query packs and interactive sessions share the indexed snapshot. Both paths
  parse the full checkout. Page limits only bound output and leave TRACE depth
  unchanged.

## Follow a named parameter into call arguments

For a specific variable, argument or return location, use the [lifecycle query](lifecycle.md).


```text
TRACE PARAMETER value [IN value] [FILE value] [TO value]
```

Values are single-quoted strings or named bindings such as `:parameter`.
`IN` selects an exact origin function name and `FILE` selects an exact
origin path relative to the index root, such as `src/compose.js`. `TO`
filters displayed hops by exact callee expression, including matches on
downstream calls. For example,
`TRACE PARAMETER 'name' IN 'greet' TO 'display';` shows where a call to
`display` receives an argument based on `greet`'s `name` parameter.

Use repeatable `--param NAME=VALUE` options to provide values in scripts.
The shell accepts the same syntax with `.param NAME=VALUE`. Use `.params`
to view bindings and `.unset NAME` to clear one. Numbers, booleans, `null`
and JSON-quoted strings are decoded as scalar values. Plain text such as
`greet` binds as a string.

```sh
build/sourcequery examples/greetings --param parameter=name --param caller=greet \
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

### Trace a method parameter

Use the method's declared name in `IN`. Select the file relative to the
indexed directory. For example, run this from the checkout.

```sh
build/sourcequery examples/java \
  -q "TRACE PARAMETER 'name' IN 'greet' FILE 'demo/app/Greeter.java'"
```

In [Greeter.java](../examples/java/demo/app/Greeter.java), `greet` assigns
`name` to `person` and passes it to `this.render(person)`. The trace follows
`render(text)` into `Formatter.display(text)`, where `label` receives the
value. The last call to `System.out.println` is visible, but the example
contains no matching implementation to follow.

A call can appear in the call graph without forwarding a parameter.
If you add `this.reset()` to `greet`, for example, `CALLS FROM 'greet'`
will show the call. It has no explicit arguments, so the trace of `name`
will skip it. See the
[language coverage](#scope-of-the-index) for static resolution limits.

### Follow calls across files

`TRACE` follows statically resolved calls and their argument-to-parameter
bindings for as many hops as the graph permits. The origin's local calls
count as hop 1. An argument that reaches a return can continue at the
matching call site. An active parameter reached recursively ends that branch. Separate branches
can reach the same parameter. The default output shows a tree rooted at
each origin parameter, with arguments, receiving parameters when resolved,
call locations, local aliases and hop statuses.

```sh
build/sourcequery examples/forwarding \
  -q "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js'"
build/sourcequery examples/forwarding < examples/forwarding/tour.sql
```

`compose.js` and `preview.js` both define `greet(name)`. The tour uses
`FILE 'compose.js'` to select its origin and follows `name` into
`addSalutation(person)` in `salutation.js`, then into `frame(text)` in
`frame.js`. In the last statement of the tour, `TO 'frame'` selects the
second hop.

To see both sides of the middle parameter, start there.

```sql
TRACE PARAMETER 'person' IN 'addSalutation';
```

```text
salutation.js:3:8 addSalutation(person)
   parameter person at salutation.js:3:31
   from greet argument 1: recipient at compose.js:5:26
└─ frame.js:1 frame(text) ← argument 1: message [terminal]
   at salutation.js:5:12  via message
   assigned message at salutation.js:4:11
   argument at salutation.js:5:18 → parameter text at frame.js:1:23
```

Each `from` line identifies one direct caller whose argument resolves to
the selected parameter. Here `greet` supplies `recipient`. Inside
`addSalutation`, line 4 assigns `message` and line 5 passes it to
`frame(text)`. Locations use one-based lines and UTF-8 byte columns.
A multiline call can start on a different line from its argument.
Long expressions appear as previews.

Caller lines give context for each displayed root. They don't add hops,
change rule matches or recursively search upstream. If the parameter
has no matching outgoing hops, the tree stays empty. A missing caller
means the index has no resolved link to show. The tree describes
possible calls in the code. It can't connect a network request to a
server handler or tell you which calls ran.

Use `--format classic` to print one record per hop, including breadcrumbs
with the earlier call locations and argument positions, such as `compose.js:5:12[argument 1]`. Use `.format classic`
or `.format tree` to switch the trace display in a running shell. SQL
queries use tables in either mode.

| Status | Meaning |
| --- | --- |
| `resolved` | The destination parameter has tracked forwarding and the trace can continue |
| `forwarded` | A recognized C++ library operation preserves its argument in the result |
| `returned` | The indexed function returns a value derived from this parameter to a tracked use |
| `possible` | The path crossed an unresolved call whose result was consumed. Its input may have been discarded |
| `terminal` | The destination parameter has no tracked forwarding |
| `cycle` | The destination parameter already appears on this path |
| `ambiguous` | More than one target matched |
| `unresolved` | No target could be located |
| `sink` | A JSX attribute or spread consumes this expression |
| `unsupported` | The resolver could not model this call |
| `unmapped` | The target was located, but a parameter binding was uncertain |

### Scope of the index

Sourcequery indexes named function and method definitions and the explicit
calls they contain. Selected top-level reads, JSX bindings, dynamic dispatch
and Rust initializer calls have synthetic owners. Nested JavaScript callbacks
with these references and Rust closures get separate function rows. See the
[language table guide](agent-tool.md#choose-a-table) for the new syntax rows
and the distinction between JSX sinks and tagged Rust calls.
Destructured formal parameters can leave gaps in the indexed parameter
positions. Parsed files with syntax errors may contain an incomplete index.
Check `files.has_errors` to identify them.

The tracer follows parameter references and recognized local assignments in
source order within each function. This includes direct arguments and alias
chains such as `label = name` followed by `display(label)`. Branches and
loops can lead to extra or missing matches because the tracer works from
source order. Recognized Rust `match` arm pattern bindings shadow outer
names in that arm's guard and body.

### Follow a call result

For `publish(convert(std::move(x)))`, TRACE visits `std::move` first, then
`convert`. If `convert` returns its argument or a tracked expression derived
from it, the next hop is `publish`. If it returns a constant, the branch ends.
The result may also pass through a local assignment or another return.
Nested calls must occupy the tracked expression span. Each invocation
resumes at its own caller, including repeated calls such as `f(f(x))`.

The single-argument C++ operations `std::move`, `std::forward`, `std::as_const`,
`std::move_if_noexcept` and `std::forward_like` preserve the input when
their library bodies are absent. GRAPH still reports an absent definition
as unresolved. For other unresolved calls TRACE marks downstream hops
`possible`, including in filtered output. LIFECYCLE stops at an unknown
implementation. Ambiguous targets and unsupported dispatch remain stops.

For C and C++, the extractor recognizes file-local single-line macros
that wrap a call, and a single top-level invocation that substitutes the
name of a complete function definition. Locations point into the macro
body. Conditional definitions, redefinitions, variadic macros, token
pasting, stringification and general preprocessing are outside this model.
No build scripts or project code run during extraction.

Runtime dispatch, destructuring, and member or subscript mutation can
still hide paths.

For example, in C++ `send(buffer.data(), buffer.size())`, both uses of
`buffer` are method receivers. If these are the only reads of a parameter,
`TRACE` has no argument hop. Use `LOCATE 'buffer'` to find the two reads and
`CALLS FROM` with the enclosing function name to see the calls.

Cross-file resolution uses syntax from the indexed files. Python follows
supported imports of local modules, including package-relative imports.
Python functions defined inside a module-level conditional can appear in
definition searches. The resolver excludes them as call targets because
their availability depends on the condition.
JavaScript and TypeScript follow supported static imports with relative
paths and named, default or namespace bindings. C and C++ use eligible
free-function definitions and account for file-local names and ambiguity.
C++ can also follow direct function-template calls and selected namespace
`using` declarations. The graph preserves the written call expression.
Rust supports selected module paths and `use` bindings. For cross-file
module hops, it looks for the nearest enclosing directory containing
`main.rs` or `lib.rs` and skips hops whose crate ownership is ambiguous,
such as modules beside both roots. Cargo target metadata is outside this
model. Go resolves same-package functions and supported directory-relative
package imports. Dynamic calls, arbitrary package resolution, overload
selection and type inference are outside this model.

### Method targets

GRAPH, TRACE and LIFECYCLE use the same static call targets. A resolved
target identifies an indexed definition. It cannot guarantee runtime
dispatch. TRACE also requires the argument to bind to a tracked parameter.

- In C++, a named local or parameter of explicit class type can establish
  the receiver for `obj.run(x)` or `ptr->run(x)`. The resolver considers
  implicit calls inside a class, `this->run(x)` and qualified static
  methods, including definitions in a separate source file. It uses
  declarations to block known overloads and virtual dispatch.
- For `auto engine = snapshot(); engine.query(text);`, the resolver can
  follow a uniquely resolved zero-argument factory with an explicit return
  type. It looks up the return type at its declaration, including a trailing
  return type. A call with arguments, a deduced factory return type, or a
  competing declaration can prevent inference.
- Named member fields can supply a receiver type, as in `panel.writer.save(x)`
  and `this->writer_->save(x)`. Each step needs a visible declaration and
  matching value or pointer access. Shadowed fields, arrays, smart pointers,
  indirect calls and incomplete inheritance information can stop lookup.
  Full C++ type deduction is outside the resolver.
- Python can follow `self.paint(x)` inside a simple module-level class.
  The implicit receiver supplies the first parameter. Known subclasses,
  decorators, rebinding and other signs of dynamic dispatch can prevent
  a match. The checks cover the defining file and selected direct imports.
  Dynamic modifications, re-exports and unindexed subclasses can change
  runtime behavior.
- JavaScript and TypeScript can follow direct private method calls such
  as `this.#paint(x)` in supported classes. Public, computed and optional
  method dispatch can remain unsupported. Direct method bodies can also
  call unshadowed module helpers.

The [Java](languages/java.md), [C#](languages/csharp.md) and
[Ruby/Rails](languages/rails.md) guides describe which method calls resolve
statically. Their file extensions and `files.language` values are
`.java` (`java`), `.cs` (`csharp`) and `.rb` (`ruby`). You can index them in
one directory. Each resolver looks up methods within its own language.

## Schema

| Table | Important columns |
| --- | --- |
| `files` | `id`, `path`, `language`, `has_errors` |
| `language_totals` | `language`, `files`, `definitions`, `call_sites`, `files_with_parse_errors` |
| `functions` | `id`, `file_id`, `name`, `line`, `column`, `end_line` |
| `parameters` | `id`, `function_id`, `name`, `position`, `line`, `column` |
| `calls` | `id`, `function_id`, `callee`, `line`, `column` |
| `arguments` | `id`, `call_id`, `text`, `position`, `line`, `column`, `offset` |
| `argument_links` | `argument_id`, `target_parameter_id`, `status` |
| `parameter_uses` | `parameter_id`, `argument_id`, `line`, `column`, `via` |
| `flows` | `path`, `language`, `function_name`, `function_line`, `parameter`, `parameter_position`, `callee`, `call_line`, `argument`, `argument_position`, `via`, `file_id`, `function_id`, `parameter_id`, `call_id`, `argument_id` |

IDs apply to a single index. Lines, byte columns and parameter or argument
positions start at 1. An argument's `offset` starts at byte 0 of the file.
`flows` has one row per parameter and matching argument. `via` is empty for
direct references and lists recognized aliases separated by ` -> ` for
indirect references. When several local aliases connect the same parameter
and argument, `via` shows a shortest chain, breaking ties by reference order
in the expression. Distinct call paths remain separate in `TRACE`.

`argument_links` records call-argument resolution before the trace checks
for cycles. Its target ID is set for `resolved` links and joins to
`parameters.id`.

The engine accepts statements up to 100,000 UTF-8 bytes. SQL statements
have execution budgets of two seconds and roughly ten million SQLite
virtual machine instructions. The 4 MiB limit on values and encoded rows
applies to user-written SQL. Builtins such as `LOCATE` can read larger
indexed values. SQL results return up to 1,000 rows and 8 MiB per statement and
report truncation on standard error. Add `WHERE`, `ORDER BY` and `LIMIT`
to narrow large SQL results.

`TRACE` returns all matching paths. A highly branching graph can require
substantial memory and time. Use `IN` and `FILE` to choose the
origin, or `TO` to show selected calls along the paths. The shell
abbreviates long display fields with `…` and escapes control characters.

## Run the tests

```sh
utils/run_unit.sh
utils/run_smoke.sh
```

## Look up an API by name

Use `DANGEROUS` for an offline reference on a known API. In the shell, enter
one exact, case-sensitive name as a single-quoted string or a text binding.

```sql
DANGEROUS 'snprintf';
DANGEROUS 'dangerouslySetInnerHTML';
```

The result explains a risk, suggests a migration, lists cases to test and
links to documentation. For example, a bounded formatting call can still
truncate output. The React prop `dangerouslySetInnerHTML` has its own entry
and accepts the alias `dangerousinnerhtml`. The DOM property `innerHTML`
has different semantics.

A one-shot lookup skips indexing, even if a path was supplied.

```sh
build/sourcequery --param api=strcpy -q 'DANGEROUS :api'
```

This is a curated reference. A match says nothing about how a particular
project uses the API. An unknown name returns a coverage note.

## Look up a source location

`LOCATE ':name'` and `LOCATE 'name'` find uses of the exact, case-sensitive
formal parameter `name` across indexed functions. `LOCATE :parameter` reads
the name from a text binding, such as `--param parameter=name`.

For example, start `build/sourcequery examples/greetings` and enter

```sql
LOCATE ':name';
```

Each row gives the index-relative path, one-based source line and UTF-8 byte
column of the identifier, its enclosing function, and the formal parameter.
When an identifier occurs in an indexed call argument, the row includes the
written callee and one-based argument position of the innermost call. Repeated
identifiers in the same argument have separate rows. Reads such as conditions,
return expressions, and use as a callee have null call and argument fields.
`via` shows the local assignment chain when a use refers to the parameter
through an alias. Direct references have an empty `via` field.

The lookup covers recognized identifier uses in indexed function bodies and
follows the parser's local binding and assignment model. Function signatures,
outer parameter captures in nested functions, unindexed calls and macro
expansions, and cross-function alias tracking are outside that model. Alias
tracking follows source order and does not establish which branch executes.
The ordinary query result limits apply.

`LOCATE value LINE n` lists indexed functions whose source ranges contain
line `n`, including nested definitions. It reports one row per argument
for calls that start on that line. Calls without arguments have null
argument columns. Containing functions without calls on the line have
null call and argument columns.

Use a single-quoted exact path relative to the index root, or a named text
binding such as `:path`. Lines are positive decimal integers starting at 1.
For example, start `build/sourcequery examples/greetings` and enter the
following statement.

```sql
LOCATE 'py/greetings.py' LINE 7;
```

The result includes the path, function name, start line and byte column,
end line, callee, the call's start line and byte column, and the argument
position and text.

## Index storage and parallel readers

Sourcequery builds one index per session. The engine keeps small indexes in
memory. With 10,000 or more files, 100,000 or more combined function,
parameter, parameter use, call and argument rows, or 8 MiB of argument text, it builds a
SQLite file in a private temporary directory. Set `TMPDIR` to a trusted
directory with enough disk space. The temporary database includes source
excerpts and paths. The last connection removes the database on normal
shutdown. A crash or forced termination can leave a `sourcequery-XXXXXX`
directory behind. Consider this when working with confidential sources.

Native clients can call `QueryEngine::reader()` before starting worker threads.
Use one connection per worker. Each reader has independent named bindings,
a fresh execution budget per query and the same read-only rules. Small
in-memory indexes are copied into worker connections. Larger indexes share
one disk file. Readers keep their snapshot alive even if the original engine
closes or the application reloads the repository. Use a thread-safe SQLite build.

Parsing and link resolution still use memory during index construction.
The disk threshold limits SQLite storage pressure and does not bound overall
peak memory. A database size threshold alone cannot demonstrate support for
a repository the size of Chromium.
