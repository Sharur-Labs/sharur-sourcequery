# Sharur Sourcequery desktop preview

This optional Qt 6 Widgets application uses the same Tree-sitter parsers,
read-only SQLite index and query engine as the command line. Its **Trace
explorer** follows a selected parameter into call arguments, and **Query
workspace** runs native SQL and Sourcequery commands. The desktop is a
preview for [v0.3](roadmap.md), with [separate installation](../docs/desktop-install.md). The default `make`, CLI tests and CLI package require no Qt.

## Run the exhibition example

Install the [CLI build prerequisites](../README.md#quickstart), plus
`pkg-config`, `qt6-base-dev` and `qt6-base-dev-tools` on Debian or Ubuntu.
Run these commands in the checkout.

```sh
make -j4 gui
build/sourcequery-gui gui/exhibition
```

Choose `exhibit.py`, `prepare_exhibit` and `title`. Click
**Run trace** or press **Ctrl+Enter**. Expand the three branches. Two begin
at the same call site, where the guide uses the same value twice. Select a
node to compare argument positions and the receiving parameters. The
inspector highlights the caller's source line. Arrow keys navigate the
tree. **Ctrl+C** copies the selected node's details when the tree has focus.
Use **Ctrl+O** to choose another folder or reindex the current one.

For traces with 10,000 hops or more, **Expand next branch** opens the
next collapsed branch in display order, starting at the selection. Smaller
trees offer **Expand all**. You can reach every hop with the arrow keys
or by opening individual branches. This display choice leaves TRACE
traversal unlimited.

## Code map

Open **Code map** for a repository-wide view. Each top-level folder starts
as a cluster. Arrows point from callers to callees, numbers count resolved
call sites and a loop represents calls within a cluster or a recursive
function. The status bar reports calls with no unique target.

1. Drag the background to pan. Zoom under the pointer with the wheel,
   pinch, or use **+** and **−**. **Fit** returns the current graph to view.
2. Double-click a folder to reveal its contents or a file to reveal
   functions and methods. **Back** returns to the previous grouping.
   **Overview** resets the map.
3. Press **Ctrl+F** and enter a name, file path or `#function_id`. Select a
   match or press Enter for the first match. Focus a function to follow
   connections in both directions. Choose one through six hops.
4. Select a function and use **Open in Repository** to see the source.
   **Copy graph query** copies a [GRAPH CALLS AROUND](../docs/querying.md#explore-the-code-graph)
   statement for that function and radius. Use it in the CLI or REPL on
   the same indexed sources. Reloading resets the map and its IDs.

Arrow keys select nodes, Shift+arrows pan, Enter activates the selection
and Home fits the graph. Incoming connections highlight in teal and outgoing
connections in amber. A scene draws up to 120 nodes and 300 links. When
the status bar reports hidden items, search for a specific file or definition
or focus a smaller neighborhood. The CLI can page through all call sites.

## Repository

Open **Repository** to browse folders, files, functions and methods.
Select a definition to see its source and one hop of callers and outgoing
calls. Both sides show up to eight sites per page. Select a call site or
definition link to open that location in the source pane.

Incoming calls include sites whose target the engine can identify, even
when the call takes no arguments. Ambiguous and unresolved calls remain
visible on the outgoing side without a link to a guessed definition.
Use the [Java example](../docs/querying.md#trace-a-method-parameter) to
compare the call graph with a parameter trace through two methods.

With **Reload** or **Ctrl+R**, the previous snapshot stays available until
the replacement is ready. **Cancel indexing** discards a pending replacement.
Cancellation is cooperative. An active parser or filesystem operation may
finish first. The desktop restores matching definitions by path and position
and clears stale selections when it cannot confirm their identity.

### Reuse parsed files

Run `build/sourcequery-gui --cache-index /path/to/project` to opt into
persistent parser records. This writes **source bytes** and parser output
to the application cache under Qt's user cache directory. On Linux this is
normally `$XDG_CACHE_HOME/Sharur/Sharur Sourcequery`, falling back to
`~/.cache/Sharur/Sharur Sourcequery`. Close the app before clearing those
records. Omitting the flag disables both cache reads and writes.

Each refresh reads current source and rules, reuses parser output for exact
matches and rebuilds the SQLite index and relationships. Missing, stale or
damaged records fall back to parsing. A file or serialized payload over
64 MiB bypasses cache storage and remains eligible for indexing.

## Query workspace

Run `OVERVIEW;` to find functions and their parameters. Select a result,
right-click and choose **Explore function**. Pick a call direction or
parameter to draft a query. Inspect the draft and press **Ctrl+Enter** to
run it. **Build query** also offers **Locate parameter** (enter `:name`)
and **Overview summary** for the language totals.

Press **Ctrl+Space** for suggestions based on the current query and index.
A unique match replaces the token. Select from the menu when several
match. Long lines wrap without inserting newlines.

For a worked example, open the `examples/input-greeting` directory as the
workspace and use **Open script** to load its `tour.sql`. Run all three
queries to compare the command-line and browser inputs with the control.
See the [example guide](../examples/input-greeting/README.md).

Press **Ctrl+K** to move to the query editor. Enter a statement or open a
UTF-8 `.sql` file, then press **Ctrl+Enter**. The editor runs selected text
when there is a selection. Use **Build query** to assemble a name or
coordinate query, **Bindings** to set typed values for `:name` placeholders,
and **Schema** to inspect the tables and views for the current index.

The request list records which generation each submission used. Requests
can finish in a different order. The workspace keeps up to 12 requests
with a 24 MiB result budget per request. A standalone `TRACE` can exceed
that budget. The most recent such trace keeps all its rows. Earlier
oversized traces keep their history entries and row counts with a notice
to rerun the query to see its rows again.

For a multi-statement script, choose the number of readers and use **Strict** to
flag partial indexing or a truncated result. With one reader you can clear
**Continue after errors** to stop on the first error. **Copy status** copies
CLI-compatible coverage and per-statement JSON Lines to the clipboard.

Select a result row to preview its source. `TRACE` supports both tree and
classic table views. Press **Ctrl+R** to reload the open folder while keeping
bindings and valid trace selections. Earlier results keep their generation
and require a fresh query for source navigation after a reload.

The command builder can start a `LIFECYCLE` query from an index-relative
path, line and UTF-8 byte column. Select a destination only when you want
evidence that reaches that coordinate. Use **Help** for commands, examples,
and the native version. An exact offline migration reference works before
opening a folder. Legacy prototype flags remain CLI-only.

## Reading the result

The function selector includes the definition's line and UTF-8 byte column.
The backend restricts the origin by parameter ID. TRACE follows resolved
arguments until forwarding stops or a cycle closes. It has no depth cap. See [the trace guide](../docs/querying.md) for resolution limits.

Source previews check the current bytes against the indexed SHA-256. Reopen
the folder to pick up edits. The inspector displays at most 201 nearby lines
and 64 KiB while keeping original line numbers. If an individual line is
too long, the inspector shows a message. Opening another node moves the
excerpt. The source pane is read-only.

## Verification

```sh
make -j4 gui-test
QT_QPA_PLATFORM=offscreen build/tests/gui/window_test "$PWD/build/sourcequery" build/screenshots
```

The backend and Qt Test suites use temporary projects. They compare a
branching trace with classic CLI output and exercise the controls, Unicode
positions, large trees, recovery and shutdown. The second command also
captures both views at two window sizes. See the [paired acceptance matrix](parity.md).
The GUI currently targets Linux. Development
testing used Qt 6.8.2. Override `QT_RCC` if your Qt resource compiler is
outside the Qt Core libexec directory.

## Fonts

The application embeds unmodified Google Fonts TrueType files for
[Bricolage Grotesque](https://github.com/google/fonts/tree/main/ofl/bricolagegrotesque),
[IBM Plex Sans](https://github.com/google/fonts/tree/main/ofl/ibmplexsans) and
[IBM Plex Mono](https://github.com/google/fonts/tree/main/ofl/ibmplexmono).
The corresponding SIL Open Font Licenses are in [fonts](fonts/) and the Qt
resources. The Sharur mark follows the supplied brand kit.

## Try the experimental tools

The **Experiments** tab exposes eight optional tools. Select the unpacked
[experiment gallery](experiments.md) as the trusted installation. Use a
directory separate from the code you’re exploring. Select an experiment
and enter its inputs, then choose **Run experiment**. Merely switching tabs
does not launch an analysis. The other workspaces run without the gallery.
