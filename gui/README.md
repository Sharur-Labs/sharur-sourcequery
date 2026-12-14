# Sharur Sourcequery desktop preview

This optional Qt 6 Widgets application uses the same Tree-sitter parsers,
read-only SQLite index and query engine as the command line. Its **Trace
explorer** follows a selected parameter into call arguments, and **Query
workspace** runs native SQL and Sourcequery commands. The desktop is a
post-v0.1 preview. The default `make`, CLI tests and CLI package require no Qt.

## Run the exhibition example

Install the [CLI build prerequisites](../README.md#quickstart), plus
`pkg-config`, `qt6-base-dev` and `qt6-base-dev-tools` on Debian or Ubuntu.
Run these commands in the checkout.

```sh
make -j4 gui
build/sourcequery-gui gui/exhibition
```

Choose `exhibit.py`, `prepare_exhibit` and `title`. Set depth to 4 and click
**Run trace** or press **Ctrl+Enter**. Expand the three branches. Two begin
at the same call site, where the guide uses the same value twice. Select a
node to compare argument positions and the receiving parameters. The
inspector highlights the caller's source line. Arrow keys navigate the
tree. **Ctrl+C** copies the selected node's details when the tree has focus.
Use **Ctrl+O** to choose another folder or reindex the current one.

## Query workspace

Press **Ctrl+K** to move to the query editor. Enter a statement or open a
UTF-8 `.sql` file, then press **Ctrl+Enter**. The editor runs selected text
when there is a selection. Use **Build query** to assemble a name or
coordinate query, **Bindings** to set typed values for `:name` placeholders,
and **Schema** to inspect the tables and views for the current index.

The request list records which generation each submission used. Requests
can finish in a different order and always keep their own results. For a
multi-statement script, choose the number of readers and use **Strict** to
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

## Find lifecycle events

On the experimental desktop branch, **Find events** takes an exact indexed path
and a source line. It opens the same event records as `EVENTS 'badges.js' LINE 2`
against the [example project](../examples/events/). The event table prioritizes
symbol, kind, and UTF-8 byte column. Select a row to highlight that event in
source, then choose **Use as start** to load the native lifecycle query into the
editor. To add a destination, leave that draft in the editor, find the second
event, and choose **Use as destination**. Review the statement and run it when
ready.

Rows with unavailable or ambiguous selectors still link to source. Find the
event again after reloading the index before using it in a lifecycle query.

## Reading the result

The function selector includes the definition's line and UTF-8 byte column.
The backend restricts the origin by parameter ID before applying result
limits. Depth ranges from 1 to 16. A partial index or capped result gets a
warning. See [the trace guide](../docs/querying.md) for resolution limits.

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
does not launch an analysis. The other two workspaces run without the gallery.
