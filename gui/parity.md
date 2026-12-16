# CLI and desktop query parity

Build the optional **Qt desktop preview** with `make gui`. Run `make gui-test`
against the same native CLI build to exercise both frontends. The CLI release
artifact and the default build stay independent of Qt.

| CLI operation | Desktop companion | Verification |
| --- | --- | --- |
| Project `PATH`, invalid directory, `.reload` | **Open folder**, **Reload** or Ctrl+R. The request list records the index generation. | Index the fixture, hold a reader across reload, verify the new project count and retained old count, and confirm an invalid path keeps the last successful generation. |
| `SELECT`, `WITH`, piped script or `--pack`, `.schema` | Query editor, **Open script**, and **Schema**. Type, raw value and display value remain distinct. | Compare typed integer, text and NULL, escaped controls, errors and zero-row status. Open a multi-statement file and compare native CLI coverage and case records with desktop JSON Lines. |
| `--param`, `.param`, `.params`, `.unset` | **Bindings** sets, inspects, replaces and unsets text, integers, real numbers and NULL. | Verify missing-binding diagnostics and that a committed integer stays typed and survives reload. |
| `DEFINITIONS`, `CALLS TO`, `CALLS FROM`, `OVERVIEW` | Same editor commands and **Build query** shortcuts. Open an indexed source location from a row. | Check exact definition and outgoing call positions on the fixture, and inspect parse coverage in status records. |
| `OVERVIEW SUMMARY` and function rows | **Overview summary** builder and **Explore function** menu | Check quoted paths and draft a parameter trace from a function row. |
| Tab completion and wrapping | **Ctrl+Space** and soft wrap in the query editor | Complete a keyword and verify the editor wraps to the viewport. |
| `LOCATE` | Enter the command or build it from a file and line or an exact parameter. Select **Locate uses of** on a function row. | Verify returned call-site location links to the matching source line. Dedicated preview fixtures check Unicode/BOM alignment. |
| `TRACE`, `--format tree` and `--format classic` | **Trace explorer**, or the query workspace's **Tree** and **Classic table** views. | Compare five CLI edges with the explorer and workspace results, including resolved, unresolved and cyclic stops, and verify the selected caller location. |
| Exact offline migration reference | **Build query → Offline API reference**, or enter the exact command in the editor. | Known and unknown exact names produce native reference rows with no repository open. |
| `LIFECYCLE` | **Build query → Lifecycle** or type the same command. Both endpoints take indexed paths, lines and byte columns. | Build the forwarding fixture command from two coordinates, compare the CLI and desktop row counts, and open the receiving function at the exact UTF-8 byte column. |
| `.help`, `--help`, `--version`, `.quit` | **Help** shows the desktop controls, native version and CLI usage. Closing discards queued requests and drains active requests. | The existing Qt stress suite checks closing during a worker operation. Legacy prototype flags stay in the separate CLI surface. |
| Parallel readers, `--jobs`, `--strict`, `--status-json` | Start independent requests, set **Readers** and **Strict**, then **Copy status**. Single-reader submissions also offer fail-fast. | Compare case IDs, order, errors, zero-row successes on nonempty indexes, empty-project failures and index coverage with CLI JSON Lines. A held request finishes on its original generation while a fast request and reload complete. |
