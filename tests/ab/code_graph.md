# Code graph CLI A/B probe

Build a pre-graph revision and a candidate with the same compiler and flags.
Run the probe from the candidate checkout with Python 3. The fixture uses
POSIX filenames with spaces, quotes, Unicode and a backslash.

```sh
python3 tests/ab/code_graph.py /tmp/sq-before-graph build/sourcequery
```

The probe compares exit codes, stdout and stderr for legacy navigation,
`TRACE` in both output layouts, `LIFECYCLE`, SQL, repository rule labels and
strict query-pack failures. It generates a separate project for the `GRAPH`
checks. Those checks cover typed JSON, stable IDs and joins, an empty file,
an isolated function, syntax errors, cross-file zero-argument JavaScript
calls, Java overloads, unresolved and unsupported calls, and distinct sites
for repeated calls on the same line. The probe follows cycles in both
directions, checks shortest hops and page boundaries, and compares ordered
output with one and six readers. Mixed packs check `--status-json` and the
first `GRAPH` query after `LIFECYCLE`.

Use `--scale-files` to generate a larger repository and report median
wall-clock time over three launches per command. The measured wall time
includes indexing and CLI startup. Each generated file has two functions
and a resolved zero-argument call. The probe checks an identical SQL query
on both binaries and measures a cold `GRAPH CALLS LIMIT 1000 JSON` page on
the candidate. It also compares that page through multiple readers. The
timings are descriptive and vary with the host and filesystem cache.

```sh
python3 tests/ab/code_graph.py /tmp/sq-before-graph build/sourcequery --scale-files 2000
```
