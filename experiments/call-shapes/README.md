# Call-shape report experiment

When choosing examples for a function or studying whether a signature change
would affect its callers, it helps to see which parameters callers supply
together. This experiment groups indexed call sites for one definition by their
explicit argument bindings and includes the source evidence for each group.

Build Sourcequery with `make` from the repository root. Run the report against
the included fixture.

```sh
experiments/call-shapes/report.sh experiments/call-shapes/fixture labels.py label
experiments/call-shapes/verify.sh
```

The arguments are `INDEX_ROOT DEFINITION_FILE FUNCTION [LINE [COLUMN]]`.
`DEFINITION_FILE` is an exact index-relative path. Use the definition line and
byte column to distinguish same-name definitions in that file. Set `SOURCEQUERY`
to an executable path to use another native build. The script binds the selector
values to a query against Sourcequery's public SQL tables. [SQL query](report.sql)

The fixture illustrates three shapes for `labels.py`'s `label`.

| Call sites | Supplied | Omitted | Uncertain |
| --- | --- | --- | --- |
| 2 | `title` | `prefix`, `suffix` | |
| 1 | `title`, `prefix`, `suffix` | | |
| 1 | `title` | | `prefix`, `suffix` |

Each `shape` row counts static call sites. The `linked call` rows list the
call-site location, the callee expression as written, and the status of each
indexed argument. A formal appears as `supplied` when a resolved link points to
it. The report uses `omitted` for other indexed formals when every recorded
argument links to the selected definition and both files parsed without errors.
With an unmapped or unlinked argument or a parse error, those formals appear as
`uncertain`. In the fixture, `decorate(title, *extras)` supplies `title` and makes
the other assignments uncertain.

`candidate` rows list same-spelling calls that have no positive link to any
definition. They remain outside the shape counts. The fixture's `label()` has
no argument record to tie it to a target. Its `label(*extras)` has an unmapped
argument. The alias `decorate(*extras)` has neither a matching spelling nor a
resolved argument, so it falls outside the report. Likewise, the `label(title)`
call linked to `alternate.py`'s definition contributes only to a report for that
definition.

Interpret counts as static call sites. Runtime frequency requires execution
data, and defaults and requiredness come from the signature. The index can
miss calls through dynamic dispatch, top-level calls, and formals it cannot
represent. The shell caps displayed cell lengths and result size. The source
locations let you inspect long arguments, and the shell reports when it
truncates the result.
