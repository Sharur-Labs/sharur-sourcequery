# v0.3 whole-codebase explorer

## Product direction

Use the Sourcequery engine to index an entire repository and visualize its structure, functions and traces. The v0.1 release stays focused on the CLI. The [Qt preview](https://github.com/Sharur-Labs/sharur-sourcequery/pull/35) is a prototype for interaction and accessibility testing. The v0.3 release target moves the native GUI forward from v0.5. It remains a separate binary and release.

## Proposed experience

1. Open a repository and see which files are indexed, skipped, incomplete or still pending. Navigate packages, directories and files before expanding individual functions.
2. Select a function by location, including when another file defines the same name. Show incoming and outgoing calls. Distinguish resolved, ambiguous and unresolved relationships.
3. Select an argument, parameter or return. Expand branches and joins, see why a path stops and jump to the supporting source. Keep the corresponding Sourcequery command available for the REPL or a CI pack.
4. Refresh after edits. Preserve the previous view until the new snapshot is usable and flag selections that no longer identify the same code.

## Engineering questions to test

- Can the engine retain an index between launches, invalidate changed dependencies and agree with a clean rebuild? Track time, disk use, peak memory and mismatches.
- Can the viewer load summaries and visible neighborhoods on demand? Measure initial view latency, expansion, frame times and cancellation while indexing. Hundreds of thousands of definitions make drawing every node at startup impractical.
- Can each view identify the repository snapshot and exact source location independently of Qt? Test duplicate names, moved files, Unicode coordinates, cycles and branch joins.
- Can the viewer and CLI work independently with compatible engine versions? Test separate installation, upgrade, rollback and release artifacts.

## Baseline and limits

The CLI scale measurements cover generated source files. They establish a reference point for backend resource use. They do not establish responsiveness of a graphical view, persistent indexing or full coverage of Chromium. The depth experiment shows why a visible path can coexist with an incomplete traversal. Preserve both facts in any graphical summary.

The workflow and tests above are proposals. Binary naming, version compatibility policy, supported platforms and release dates remain open.
