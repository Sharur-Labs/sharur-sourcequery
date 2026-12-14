# Sharur Sourcequery desktop preview

This optional Qt 6 Widgets application explores one parameter at a time using
the same Tree-sitter parsers, in-memory SQLite index and trace engine as the
command line. The GUI is separate from v0.1. The default `make` and CLI tests
still work without Qt.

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
captures the two tested layouts. The GUI currently targets Linux. Development
testing used Qt 6.8.2. Override `QT_RCC` if your Qt resource compiler is
outside the Qt Core libexec directory.

## Fonts

The application embeds unmodified Google Fonts TrueType files for
[Bricolage Grotesque](https://github.com/google/fonts/tree/main/ofl/bricolagegrotesque),
[IBM Plex Sans](https://github.com/google/fonts/tree/main/ofl/ibmplexsans) and
[IBM Plex Mono](https://github.com/google/fonts/tree/main/ofl/ibmplexmono).
The corresponding SIL Open Font Licenses are in [fonts](fonts/) and the Qt
resources. The Sharur mark follows the supplied brand kit.
