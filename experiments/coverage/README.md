# How complete is an exact call lookup?

This experiment looks up the written callee expression in indexed call sites.
It uses one in-memory SQL index to count matches and read bounded pages. The
verification creates a synthetic fixture with 1,005 `render` calls, including
identical calls on one line. With the default page size it returns 1,000 rows
on page one and five on page two. All 1,005 rows have distinct index call IDs.

From the repository root, run the experiment and its controls:

```sh
experiments/coverage/verify.sh
```

Use the same C++17, SQLite and pinned Tree-sitter dependencies as the native
build. The build script accepts `SQLITE_DIR` for a custom SQLite installation
and `COVERAGE_BUILD_DIR` for a separate build directory. To run an exact lookup
against a chosen directory, build the experiment separately:

```sh
experiments/coverage/build.sh /tmp/sourcequery-coverage
/tmp/sourcequery-coverage /path/to/source render 250 > calls.tsv
```

The optional page size accepts integers from 1 to 1,000 and defaults to 1,000.
TSV on standard output contains the relative path, line, byte column,
enclosing function, exact callee and index call ID. On standard error the program
reports the indexed match count, the rows returned and still remaining on each
page, and the final returned count. The continuation uses the last emitted
path, line, byte column and call ID against the same index. That last ID breaks
ties even if a location is shared. IDs apply to this invocation.

## Reading the coverage report

- **Indexed matches** count only call records whose callee expression matches
  exactly. The query reads syntactic call records and uses case-sensitive
  spelling, including any qualification. Top-level calls and other syntax the
  parser does not index are outside the count.
- **Partial parse paths** list every indexed file flagged with syntax errors and
  the number of visible spelling matches in each. A count of zero for such a file
  is compatible with calls in portions the parser could not extract.
- **Discovery skip warnings** report paths the native discovery step marked as
  unreadable, oversized or invalid UTF-8, among other reported errors. The count
  is a count of warnings. It excludes unsupported file extensions, symlinks and
  ignored directories, which discovery silently skips.

The continuation drains the indexed matches automatically. If the SQL engine
shortens a page to fit its result budget, the next page starts after the last
row actually emitted. The experiment reports an error if it cannot continue.
Its complete result covers the index built at startup. Changes to source files
after indexing appear on a new run.

The verification checks the final page, a positive page size of 257 with the same
rows, an exact 1,000-row result, a zero-match query, a recoverable syntax error,
invalid UTF-8, and files outside the normal discovery rules.
