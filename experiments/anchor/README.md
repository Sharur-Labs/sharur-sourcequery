# Function navigation by exact definition location

Start from a definition's repo-relative index path, line and UTF-8 byte column.
The prototype lists the calls written inside that definition and the indexed
callers that the native resolver ties to the same definition. Imports and
aliases can contribute incoming sites even when the written callee differs.

## Run on the fixture

From the repository root, build the normal CLI and the experimental driver.

```sh
make
experiments/anchor/build.sh
build/anchor experiments/anchor/fixture lib.js 1 8
```

This selects the start of `function format` after `export ` in `lib.js`. Query
the normal index if you need to find the start coordinates first.

```sh
build/sourcequery experiments/anchor/fixture -q "
SELECT files.path, functions.name, functions.line, functions.column
FROM functions JOIN files ON files.id = functions.file_id
WHERE files.path = :path ORDER BY functions.line, functions.column" \
  --param path=compose.js
```

The driver requires a single definition at the supplied path and coordinates.
Line and column start at 1. A column counts bytes from the start of the line.
The anchor points to the definition start, which can precede the function name.

## Compare the two questions

Query the same synthetic fixture for calls spelled `format`.

```sh
build/sourcequery experiments/anchor/fixture -q "
SELECT files.path, calls.line, calls.column FROM calls
JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id
WHERE calls.callee = :written ORDER BY files.path, calls.line, calls.column" \
  --param written=format
```

| Site | Spelled `format` | Resolved into `lib.js:1:8` |
| --- | --- | --- |
| `compose.js:5:3`, `makeLabel(name)` | | Yes |
| `direct.js:4:10`, `format(label)` | Yes | Yes |
| `lib.js:10:10`, `format("Guest")` | Yes | Yes |
| `unrelated.js:6:10`, `format(title)` | Yes | |

Both queries return three sites. Two sites overlap. The anchor includes the
import alias, while the spelling query includes the local `format` in
`unrelated.js`. On this fixture, spelling has precision and recall of 2/3 for
the selected definition under the resolver's model.

Further exercises:

| Definition to pass after the fixture path | What the fixture demonstrates |
| --- | --- |
| `lib.js 9 8` | `fallback()` resolves to `defaultLabel` with zero indexed arguments and zero argument-link rows. |
| `compose.js 3 8` | The outer `greet` has a resolved `makeLabel` call and an unsupported local `greet` binding. |
| `compose.js 4 24` | The nested `greet` has one outgoing `innerCaption` call. The resolver marks this nested context unsupported. The `é` earlier on the line makes byte column 24 differ from character column 23. |
| `palette.cpp 3 1` | `mark(shade)` is ambiguous between two indexed overloads. Anchoring to either overload yields no attributed incoming call. |
| `partial.js 1 8` | A definition recovered from a partially parsed file remains selectable and carries a parse-error marker. |

## Read the evidence

The tab-separated `definition` row reports the exact identity, language,
target eligibility and parse state. Then `outgoing` and `incoming` rows report
the caller's definition location, call-site coordinates, written callee,
indexed argument count, resolution status, and target location when available.

- `resolved` means the existing syntax resolver found one indexed definition.
  Resolution applies to the call independently of parameter or argument binding.
- `ambiguous` indicates several candidates. `unresolved` indicates no unique
  supported match was found. `unsupported` covers syntax or contexts the
  resolver declines to interpret. The three states carry no asserted target.
- Incoming rows use exact definition identity. Coverage counts include all
  indexed calls by status, and `partial_file` rows name files with parse errors.
  Other omitted contexts can include module-level calls and anonymous bodies.
  Native discovery also skips ignored directory names, symlinks, unsupported
  languages, and some unreadable or oversized files. Discovery warnings appear
  on standard error. An empty incoming list can reflect incomplete coverage.

The driver uses the native parser, discovery and resolver. It compiles the
current private resolver in its own translation unit to inspect call-level
results, including sites without arguments, while the existing SQL schema and
CLI remain unchanged. The experiment follows one call edge at a time.

## Verify

```sh
experiments/anchor/check.sh
# Or supply already built experiment and baseline binaries.
experiments/anchor/check.sh /path/to/anchor /path/to/sourcequery
```

The check verifies the identities and coordinates of the incoming and outgoing
sites, alias spellings, the zero-argument call and its absent argument links,
ambiguity, partial coverage, and the separate spelling baseline.
