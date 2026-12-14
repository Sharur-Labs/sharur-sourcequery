# Follow a value through calls, returns and branches

From the repository root, run the three examples on a single index.

```sh
build/sourcequery examples/lifecycle < examples/lifecycle/tour.sql
```

The first query selects the declaration of `title` in `publish` and the receiving
parameter of `show`. Coordinates are relative to the directory being indexed.
Count lines and UTF-8 byte columns from one. Use the start of the parameter,
argument, assignment target, return statement or call expression.

```sql
LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 SYMBOL 'title'
  TO 'board.js' LINE 1 COLUMN 22 SYMBOL 'item';
```

In this example, `caption` takes the title and returns an alias. The call
result becomes `label`. An assignment replaces it with a literal on one arm.
The other arm still passes the original value to `show` on line 9. The join
on line 6 represents the possible values after the conditional. The final
call on line 11 can also receive the original value. Selecting the literal
assignment itself as the destination returns `not observed`.

## Syntax

```text
LIFECYCLE FROM path LINE n COLUMN n [SYMBOL value]
          [TO path LINE n COLUMN n [SYMBOL value]]
          [DEPTH n]
```

Paths and symbols accept single-quoted strings or named text bindings.
Use `SYMBOL` to disambiguate events at the same position. Missing and ambiguous
anchors produce query errors. Omit `TO` to see reachable events from the
selected origin. The default depth is 32 steps. You can choose 1 through 64.
Each event, including an assignment or a return, costs a step. A `TRACE`
depth counts calls, so the two commands can take different depths to
reach the same location.

## Pick an anchor from a source line

The experimental `EVENTS value LINE n` query lists the lifecycle anchors
that start on a line. Supply the exact path relative to the index root,
using a single-quoted string or named text binding. Lines start at one.
The result includes the owning function, event kind, symbol, byte column,
and position for parameters and arguments.

```sh
build/sourcequery examples/events -q "EVENTS 'badges.js' LINE 2"
```

Line 2 has two assignment targets. The accented character in `café`
means `card` starts at UTF-8 byte column 30. Copy the command from
`lifecycle_from` and run it against the same index.

```sql
LIFECYCLE FROM 'badges.js' LINE 2 COLUMN 30;
```

`EVENTS` reports active parameters, assignments, call results, call arguments
and returns from the same graph used by `LIFECYCLE`. It skips events that
are inactive in the model, such as statements after an unconditional return.
A ready command includes `SYMBOL` when a symbol selects exactly one of
several events at the same byte position. An ambiguous event has an
`ambiguous` status and a null command. Lines with no modeled anchor
events return zero rows.

If the terminal would escape a required path or symbol, the command is
null and the status is `unavailable`. Use a named binding for the exact
text. For example, a tab in a path can be represented in a JSON-quoted
shell binding.

```text
.param path="tab\tpath.js"
LIFECYCLE FROM :path LINE 1 COLUMN 16;
```

Use the same technique with `SYMBOL :symbol` if a required symbol contains
newlines. The JSON escape `\n` supplies a newline to the binding.

## Reading the results

- `id` identifies an event within this result. Follow `parent` to find the
  preceding event. A join can have more than one incoming row. `via` records
  why the value moved. The initial row has a null parent.
- `kind`, `symbol`, `function_name`, `position` and `detail` describe the event.
  `branches` records known conditional arms. The source path, line and
  column locate the evidence.
- `destination` is `open` if you omitted the target, `reached` if the model
  found at least one path, `limited` if a traversal bound prevented a
  complete answer, or `not observed` if no modeled path reached it.
  Inspect `status` on individual rows for stops and incomplete links.
  A walk may include branches that finish elsewhere. Look for the rows
  marked `destination` and follow their parent IDs to isolate each route.

The analysis uses syntax and a bounded model of calls and assignments.
A path indicates a possible relationship. Runtime dispatch, complex mutation,
unsupported expressions and partial parses can hide relationships. An empty
search is not proof of absence. Check `OVERVIEW` and the index warnings.
The shell limits displayed results to 1,000 rows and 8 MiB. Deep recursion,
large branching paths and work limits can also stop a walk earlier.

The session keeps parsed facts until the first `EVENTS` or `LIFECYCLE`
query. It builds the graph once for the indexed snapshot and shares it
with concurrent readers. The first query can use additional time and
memory. Reload the project to include edits made since the snapshot
was built.

The first row always records the source with a null parent, even when a
cycle leads back to that event. For a capped result that reaches the
selected destination, the output puts one complete path to it first, then
fills remaining space in discovery order. Event IDs stay unchanged. The
first column can therefore skip numbers. If even a single complete path
exceeds the byte budget, the query reports an error.

A walk entering a function through an argument returns to that same call.
When a walk starts inside a function there is no prior caller context.
The engine follows the returned value to each statically resolved calling
site, including calls that pass no arguments. Unresolved and ambiguous
sites have no confirmed target. Loop bodies are modeled for one pass,
with a possible skipped entry for conditioned loops. The model does not
compute values carried across repeated iterations.
