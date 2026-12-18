# Which unchanged calls reached a different definition?

This experiment compares two indexed snapshots of a small JavaScript fixture.
It only compares JavaScript calls recorded inside indexed functions.
The `preview` function body stays byte-for-byte identical. Changing one import
from `./morning.js` to `./evening.js` moves its `render("Mira")` call from
`morning.js:1:8` to `evening.js:1:8`. Both definition files are present and
identical in both snapshots. The report includes the call site, the callee and
both definition locations, using index-relative paths and one-based byte columns.

From the repository root, run:

```sh
experiments/retarget/verify.sh
```

This needs the same C++17 and SQLite dependencies as the native build. The build
script uses the repository's pinned Tree-sitter grammars. Set `SQLITE_DIR` for
an alternate SQLite installation or `RETARGET_BUILD_DIR` for a separate build
directory. The verification prints the positive comparison and checks that the
matching call with a stable target stays the same, unchanged snapshots give no
retargets, unresolved and ambiguous imports stay inconclusive, and a call with
edited arguments is excluded even when its target also changes. It also checks
the warnings for snapshots without JavaScript calls or shared call sites.

To inspect a pair of controlled snapshots separately:

```sh
experiments/retarget/build.sh /tmp/retarget
/tmp/retarget /path/to/before /path/to/after
```

Reports go to standard output as TSV. If either snapshot has no indexed
JavaScript call sites or the snapshots have no shared call site coordinates,
the experiment emits a warning on standard error and writes just the TSV
header.

## Evidence used

The experiment reads `files`, `functions`, `calls`, `arguments` and
`argument_links` from each in-memory SQL index. It matches a call by its relative
path, byte location and enclosing function start. The enclosing function name,
callee expression and ordered argument expressions from the index must also
agree. A shared position with multiple indexed calls is inconclusive. Inserted,
removed or moved calls are outside this comparison. The verification separately
checks that the positive fixture changed only the import line. A comparison
of other snapshots reports changes in indexed target locations, which may also
result from a moved definition or broader edits.

At least one argument must resolve to an indexed parameter, with all resolved
arguments agreeing on the same definition and no conflicting resolution status.
Zero-argument calls are indexed, but `argument_links` has no rows for them. The
fixture's `ping()` therefore produces an inconclusive result even though its
import changed. Calls with only unmapped arguments are also inconclusive.
The script stops on parse errors, discovery warnings or a truncated SQL result.
The evidence describes static resolution. The verification does not execute
either JavaScript snapshot.
