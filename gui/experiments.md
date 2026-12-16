# Experimental desktop companions

The optional Experiments panel runs the eight native prototypes from the
Sourcequery experiment gallery. Use a trusted unpacked gallery with the
`build/` binaries and `experiments/` directory. The packaged binaries target
Linux x86-64 and have the runtime requirements in the gallery's README.
The v0.1 CLI builds independently of Qt.

In **Experiments**, choose that gallery in **Trusted experiment installation**,
choose an experiment, and enter its inputs. Where a fixture is bundled,
**Use demo inputs** fills the controls. Press **Run experiment** to start a
single invocation. For the change-target comparison and the Git-history
companion, select your own snapshots or local history.

| Experiment | Inputs and output |
| --- | --- |
| Structural siblings (#17) | Source directory, index-relative definition path, and function name. Compare indexed parameter counts and call arities across languages. |
| Observed call shapes (#18) | Source directory, definition path and name, and optional definition line and byte column. See supplied, omitted and uncertain bindings. |
| Changed call targets (#19) | Before and after snapshot directories. Compare indexed targets for unchanged JavaScript calls. |
| Modeled call routes (#21) | Source directory plus start, destination and excluded waypoint definitions. Read the shortest modeled routes and their evidence. |
| Explain a call (#22) | Source directory and exact JavaScript call site. Inspect the resolver decision and argument evidence. |
| Callers of a definition (#23) | Source directory and exact definition location. Inspect outgoing sites and resolved incoming sites, including aliases and zero-argument calls. |
| Change companions (#24) | Local Git repository, index-relative focus file, base and tip revisions, and history limits. Compare focused co-edits with modeled direct calls. |
| Exact call coverage (#25) | Source directory, exact written callee, and page size. Read result rows in **Output** and page counts and coverage warnings in **Diagnostics**. |

Locations use exact index-relative file paths and 1-based lines and UTF-8 byte
columns. Use the source index or editor view to find the appropriate call or
definition. Each prototype has its own coverage limits. Keep the resolver
statuses, parse warnings, uncertain rows and page counts alongside the results.

## Execution and output

The panel launches a fixed native executable from the chosen install with
`QProcess`. Source paths, names, coordinates and revisions go into individual
arguments. The SQL-backed experiments read their fixed query files from the
installation and pass text inputs as bound values. Choosing an installation,
switching experiments or filling demo inputs leaves the process idle.

The installation must be outside the directories being analyzed. The panel
checks that executable and SQL paths stay in the chosen install, and sets the
working directory to that install. The history companion uses a verified
native Git from outside the selected repository. The panel gives its process
an explicit path to that Git and clears inherited Git repository overrides.

Output and diagnostics are rendered as UTF-8 text in separate panes. A run
can be cancelled. When the combined output exceeds 128 KiB, the panel stops
the process and retains a prefix with a visible limit notice. Exit errors
remain visible with the diagnostics.

## Integration and tests

The desktop launcher can add `sq::gui::makeExperiments(tabs)` to its workspace
tabs. The panel has no dependency on the workspace index or the query-reader
adapter. Its separate tests require Qt 6 Widgets and Qt 6 Test.

```sh
make -f gui/experiments.mk gui-experiments-test
make -f gui/experiments.mk gui-experiments-test EXPERIMENT_INSTALL=/path/to/unpacked/gallery
```

The first command tests installation confinement, native executable validation,
literal argument handling, diagnostics, the output cap, and cancellation with
a synthetic native helper. The second also runs all eight real native tools.
It uses bundled fixtures where available and builds temporary snapshot and
Git-history fixtures for the comparison tools.
