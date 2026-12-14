# Indexed source context

Use `CONTEXT` to see numbered source around a location from `TRACE`, `DEFINITIONS`,
or `CALLS`. This can show nearby imports, declarations, and the call itself.

## Native CLI

Start the shell with source context enabled.

```sh
build/sourcequery examples/forwarding --source-context
```

Run a trace, then use any reported index-relative file and line.

```sql
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' DEPTH 2;
CONTEXT 'compose.js' LINE 5 RADIUS 3;
```

`CONTEXT` accepts single-quoted paths or named text bindings. Line numbers start
at 1. `RADIUS` sets the number of lines to show on either side, defaults to 3,
and accepts 0 through 20. The CLI marks the selected line with `>`.
Add `--source-context` to enable the same command in a `-q` or `--pack` run.

## Qt query workspace

Select **Capture context**, then open or reload the project to create a new
snapshot. Run `CONTEXT` from the editor or select **Source context** in
**Build query**. From a trace, right-click the selected definition or call and
choose **Load context query for this location**. Use the target action to load
context at the resolved definition. The action loads a statement into the editor
for review before you run it.

The result table shows the line number, original text, selected-line marker, and
clipping marker. Run a fresh query before loading context from a trace in an
earlier index generation.

## Snapshot and display limits

Capture keeps original bytes from discovery in memory for the indexed snapshot.
It accepts up to 1,024 files in index order, 512 KiB per file, and 8 MiB of source
text in total. Readers for that generation share the capture. Edits and file
replacement after indexing leave the captured bytes intact until reload.
`CONTEXT` requires an exact indexed path and reads only captured bytes. It
reports when a file falls outside the capture limits.

Each result has up to 41 lines. Lines longer than 512 bytes are shortened at a
UTF-8 boundary and marked as clipped. The displays escape terminal control
characters. CRLF and LF line endings are excluded from the displayed text.
