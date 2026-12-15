# Native parameter navigation benchmark

Run `make benchmark` from the repository root. The C++17 harness parses
four synthetic Python fixtures using the native engine and exits nonzero
if their forwarding rows, scoped hop order or resolution statuses differ
from the expected results.

Each fixture follows `browse(label)` from `catalog/current.py`. A SQL query on `flows` shows immediate forwarding. Workflow A starts
with that query, selects the intended origin path, then uses SQL to look
up each callee's definition and continue from the corresponding formal
parameter when there is a unique definition. The benchmark measures two
forms of workflow B, one `TRACE` across all matching origins and one with
`FILE` for the intended origin.

Commands count calls to the public query engine. Rows count every returned
row, including A's intermediate definition lookups. Missing and extra
count forwarding rows relative to the full trace from the intended origin.

| Fixture | A commands | B commands | Expected rows | Missing in local flows | Extra in B without FILE |
| --- | ---: | ---: | ---: | ---: | ---: |
| Three-file chain | 6 | 1 | 3 | 2 | 0 |
| Duplicate origin | 4 | 1 | 2 | 1 | 1 |
| Ambiguous callee | 2 | 1 | 1 | 0 | 0 |
| Missing callee | 2 | 1 | 1 | 0 | 0 |

The scoped trace recovered all expected forwarding rows. In the duplicate
origin fixture, `FILE` removed one unrelated row from `catalog/archive.py`
and retained the downstream hop in `labels.py`. For the same call site,
the trace reported `ambiguous` when `labels.py` and `src/labels.py` were both
visible and `unresolved` when the imported module was absent.

## Refreshing an open REPL

Run `bash benchmarks/repl_refresh.sh PATH_TO_SOURCEQUERY baseline` with
the native binary. The fixture queries `card.py` using three named
bindings, then edits `prepare(label)` to `publish(label)` while the REPL
is open. The same bound trace still shows `prepare`. A fresh REPL with
the bindings restored shows `publish`. The driver also verifies that a
bare relaunch loses the bindings.

| Workflow | Actions after the edit | Result |
| --- | ---: | --- |
| Exit, relaunch, set three bindings, repeat the trace | 6 | Measured refreshed result |
| Run `.reload` and repeat the trace | 2 | Measured refreshed result with retained bindings |

Run the driver with `reload` on a build that supports the command. The
same open session showed `publish` using the original bindings after
one reload. The driver invokes the native binary through Bash and
`stdbuf`.

A repository overview grouped a separate fixture's Python, JavaScript
and Go files by language in one SQL statement, including the Go file's
parse error. The native trace already distinguished an ambiguous import
from an absent import at the same call site. Refreshing the REPL addresses
the observed stale index and binding loss together.
