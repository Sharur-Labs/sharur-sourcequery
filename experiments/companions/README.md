# Change companions

This experiment finds files worth inspecting alongside a selected file. It
compares focused co-edits from a bounded Git range with current direct call
sites modeled by Sourcequery.

From a checkout with the native build dependencies installed, run:

```sh
experiments/companions/build.sh
experiments/companions/demo.sh
experiments/companions/test.sh
```

The experiment requires Git and a POSIX environment. The build helper links
the same native index, parser, and SQL engine as `build/sourcequery`. The
demo creates its own temporary repository, and the test covers paths with
spaces, bounded history, excluded commits and working-tree changes.

## Use a local repository

```sh
build/companions /path/to/repository 'src/my file.js' BASE TIP [MAX_COMMITS] [MAX_FOCUS_FILES]
```

Replace `BASE` and `TIP` with local refs or commit IDs. The selected file
must be indexed by Sourcequery at its exact repository-relative path. The
tool reads the first-parent range `BASE..TIP`, including the tip and
excluding the base. The base must be on the tip's first-parent chain.
Changes are measured against each commit's first parent. A rename contributes
its old and new paths. The tool reads local Git objects without fetching,
switching branches or changing files. It clears inherited repository-local
Git settings so they cannot redirect the report to a different checkout.

A focused commit touches at most five paths by default. The report lists the
ID and file count of each broader commit that touches the selected file,
then leaves those commits out of the co-edit counts. Commit identities are
reported as object IDs. The scan limit defaults to 200 commits and can be
set from 1 to 500. Ranges over the limit are rejected. The focus threshold
can be set from 2 to 20 paths. Each Git subprocess has a 4 MiB stdout limit.

Current links come from Sourcequery's `argument_links` index. A file is a
neighbor when it calls a function in the selected file or receives a call
from it and at least one argument was bound to a resolved destination
parameter. The report lists each distinct call site with its direction,
callee, location, and destination definition. The source index reflects
the current working tree, including uncommitted changes, even when the
history tip points to an older commit. The usual native indexing and
query limits apply. A truncated site query fails the report.

## What the synthetic history shows

The fixture traces `greeting cards/compose.js` over
`cee9f5ed1ad5..e875c9568d5c`. The three sections are:

| Section | Fixture evidence |
| --- | --- |
| Repeated focused co-edits and current calls | `labels.js` co-edited in `30cf3e4` and `0257834`. The current `label(name)` call corroborates the pairing. |
| Repeated focused co-edits without a modeled direct call | `labels.txt` co-edited in `a634ec5` and `b9f522b`. It has no modeled call site. |
| Current call neighbors with no focused co-edits | The current `frame(caption)` call reaches `frame.js`, which was untouched in this range. |

The six-file style pass `e875c95` is listed as excluded. The report omits
files with exactly one focused co-edit. Repeated edits can reflect many
reasons, and the report preserves the commits and sites so you can inspect
the evidence. Calls with uncertain targets or argument bindings and calls
without arguments can be absent from the modeled neighbors.
