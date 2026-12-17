# Desktop A/B probes

Use separate checkouts for the baseline and candidate. Build both with the
same compiler, compiler flags and Qt libraries. The probes link the Window,
backend and native objects from the desktop build.

```sh
probe_dir=/absolute/path/to/this/checkout/tests/ab
before=/absolute/path/to/baseline
after=/absolute/path/to/candidate

for checkout in "$before" "$after"; do
  git -C "$checkout" rev-parse HEAD
  git -C "$checkout" status --short
  make -C "$checkout" -j2 gui
done

"$probe_dir/build_gui_probe.sh" "$before" "$probe_dir/trace_memory.cpp" /tmp/sq-trace-before
"$probe_dir/build_gui_probe.sh" "$after" "$probe_dir/trace_memory.cpp" /tmp/sq-trace-after
"$probe_dir/run_trace_memory.sh" /tmp/sq-trace-before /tmp/sq-trace-after 17 | tee /tmp/sq-trace-ab.txt
```

The runner tests the Trace explorer and Query workspace in separate process
launches. Each run indexes a generated JavaScript file with 17 functions.
Every function except the last calls its successor twice. Tracing the first
parameter produces 131,070 hops. Each panel runs four times per checkout, with
the first position alternating. The runner uses Linux, offscreen Qt, an
uncached index and a 3 GiB virtual-address limit. Pass a smaller number of
functions for a quicker check.

The probe records elapsed milliseconds from clicking Run to the finished tree.
It reads process RSS and the peak to date from `/proc/self/status`, in KiB. The
two result samples follow initial display and selection of a deep call site,
with 100 ms for UI events to settle before each sample. RSS includes the whole
process, and the time includes the native query. After sampling, the probe
checks the tree size and hashes every displayed cell and its parent structure.
The runner rejects differences between variants for either panel. Clicking the
deepest call on one branch also checks the source location and argument evidence.

To compare graph behavior, build the graph probe against the same checkouts.

```sh
"$probe_dir/build_gui_probe.sh" "$before" "$probe_dir/call_graph_parity.cpp" /tmp/sq-graph-before
"$probe_dir/build_gui_probe.sh" "$after" "$probe_dir/call_graph_parity.cpp" /tmp/sq-graph-after
QT_QPA_PLATFORM=offscreen /tmp/sq-graph-before > /tmp/sq-graph-before.txt
QT_QPA_PLATFORM=offscreen /tmp/sq-graph-after > /tmp/sq-graph-after.txt
diff -u /tmp/sq-graph-before.txt /tmp/sq-graph-after.txt
```

The graph probe captures incoming and outgoing cards for an imported
JavaScript function and overloaded Java methods. It opens call-site and
definition links to check their coordinates and prints the JavaScript and Java
parameter trace results for comparison.

For a separate history check, run either trace probe with `history 17` instead
of `query 17`. It renders the trace, switches to a scalar query, captures RSS
and returns to the original history entry. It verifies the restored tree
digest and origin preview. Set `QT_QPA_PLATFORM=offscreen` and apply the same
address-space limit as the main runner.

## Static resolution on a fixed checkout

Use two GRAPH-capable CLIs. Export a single snapshot so that code and
test additions in the candidate cannot inflate the site count.

```sh
snapshot=$(mktemp -d)
git archive ccc20f9 | tar -x -C "$snapshot"
python3 tests/ab/static_resolution.py /path/to/baseline /path/to/candidate "$snapshot" \
  --expect-baseline 3314 18889 --sample 32
```

The probe compares source coordinates and qualified target locations
across paged graph results. Review gains, losses and changed targets
separately. The control project checks expected edges and deliberately
unresolved calls. A corpus gain alone is no measure of precision. Omit
`--expect-baseline` for a different snapshot or baseline CLI.

### Compare factory and field receivers

To evaluate receiver inference against the first static resolver, use the
same frozen `ccc20f9` project with a baseline CLI built from `4986487`.

```sh
python3 tests/ab/static_resolution.py /path/to/4986487 /path/to/candidate "$snapshot" \
  --expect-baseline 4481 18889 --controls cpp-receivers --sample 200
```

This mode checks calls on factory results and field paths, including
pointer access, local shadowing, ambiguous overloads and virtual methods.
Review the newly linked locations against the source even when all
controlled cases pass.
