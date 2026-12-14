# Native parameter navigation benchmark

Run `make benchmark` from the repository root. The C++17 harness parses
four synthetic Python fixtures using the native engine and exits nonzero
if their forwarding rows, scoped hop order or resolution statuses differ
from the expected results.

Each fixture follows `browse(label)` from `catalog/current.py`. Local
`TRACE` shows immediate forwarding. Workflow A starts with local `TRACE`,
selects the intended origin path, then uses SQL to look up each callee's
definition and to continue from the corresponding formal parameter when
there is a unique definition. Workflow B runs one depth-three `TRACE`,
first across all matching origins and then with `FILE` for the intended
origin.

Commands count calls to the public query engine. Rows count every returned
row, including A's intermediate definition lookups. Missing and extra
count forwarding rows relative to the full trace from the intended origin.

| Fixture | A commands | B commands | Expected rows | Missing in local TRACE | Extra in B without FILE |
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
