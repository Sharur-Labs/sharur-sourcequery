# Explain one JavaScript call

This C++17 experiment looks up an indexed JavaScript call at an exact source location. It shows the written callee, the native static resolver’s status, the evidence available for that decision, and the corresponding rows in the existing `argument_links` table. It runs as a separate executable from `sourcequery`.

## Try it

Run these commands from the repository root. The build uses the normal Tree-sitter and SQLite dependencies.

```sh
make -f experiments/explain-call/Makefile
fixture=experiments/explain-call/fixtures
build/experiments/explain-call "$fixture" calls.js:4:31
build/experiments/explain-call "$fixture" calls.js:8:10
build/experiments/explain-call "$fixture" missing.js:4:10
build/experiments/explain-call "$fixture" calls.js:12:10
make -f experiments/explain-call/Makefile test-explain-call
```

Locations use the exact path relative to the index root, a one-based line, and a one-based UTF-8 byte column. The first fixture has a `café` identifier before the call, so its column is 31 in bytes and 30 in characters. A location shared by multiple indexed calls is rejected as ambiguous.

| Call | Resolver evidence | Existing `argument_links` |
| --- | --- | --- |
| `calls.js:4:31` | `choose` imports `label` from `./choices.js`. The resolver selects `choices.js:1:8`. | Argument 1 resolves to `value` at `choices.js:1:23`. |
| `calls.js:8:10` | The parser marks the call unsupported. The caller’s formal parameter `choose` shadows the file import. | Argument 1 is `unsupported`. |
| `missing.js:4:10` | The file imports `choose`, but `absent.js` is absent from the source index. | Argument 1 is `unresolved`. |
| `calls.js:12:10` | The resolver selects the same function for `choose()`. | Zero rows because the call supplies zero arguments. |

For comparison, the ordinary SQL interface exposes the same argument-level results.

```sh
make
build/sourcequery "$fixture" -q '
SELECT f.path, c.line, c.column, c.callee, a.position, al.status, p.name AS target_parameter
FROM files AS f
JOIN functions AS caller ON caller.file_id = f.id
JOIN calls AS c ON c.function_id = caller.id
LEFT JOIN arguments AS a ON a.call_id = c.id
LEFT JOIN argument_links AS al ON al.argument_id = a.id
LEFT JOIN parameters AS p ON p.id = al.target_parameter_id
WHERE c.callee = '\''choose'\''
ORDER BY f.path, c.line, a.position;'
```

## Evidence limits

The experiment uses the production resolver for function selection and the existing SQL engine for parameter links. Its experiment-only bridge compiles the resolver in the same translation unit to call its internal API. The SQL rows come from the ordinary index, including their absence at a zero-argument call.

If the index recovered from syntax errors in the caller, resolved target, or directly examined module, the report identifies the affected file. The resolver status and SQL links still describe the recovered index.

The parser stores a call support flag. A matching formal parameter proves local shadowing. A same-name assignment somewhere in a function only establishes that the parser recorded a possible local binding. The report leaves the exact reason uncertain in that case. For a named import with an explicit relative `.js` path, the experiment can distinguish a module absent from the index from an indexed module whose export did not resolve. A missing indexed module could be absent on disk or skipped by discovery. Wider import searches emit the resolver’s status with the available import evidence. The production resolver returns a unique function when it succeeds and does not expose a complete candidate list when it reports ambiguity.
